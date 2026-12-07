#include "asteroid/hardware/qnx_payloads.hpp"
#include "asteroid/json.hpp"
#include "asteroid/hardware/capabilities.hpp"
#include "asteroid/ipc/protocol.hpp"
#include "asteroid/ipc/qnx_client.hpp"
#include "asteroid/log.hpp"
#include "asteroid/security/identity_policy.hpp"
#include "asteroid/skills/manifest.hpp"

#include <cerrno>
#include <chrono>
#include <algorithm>
#include <array>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <utility>
#include <spawn.h>

extern char** environ;

namespace {

namespace fs = std::filesystem;
using asteroid::ipc::Operation;
using asteroid::ipc::Request;
using asteroid::ipc::Response;
using asteroid::ipc::Status;
using asteroid::skills::Manifest;

constexpr const char* kRuntimeVersion = "0.1.0";
constexpr auto kStartupTimeout = std::chrono::seconds(5);

union ReceiveBuffer { Request request; _pulse pulse; };

struct RunningSkill {
    pid_t pid;
    std::string service_name;
    std::string package_path;
};

std::string skill_service_name(const std::string& id) {
    return "asteroid-skill." + id;
}

void set_response(Response& response, Status status, const std::string& message) {
    response.status = static_cast<std::uint32_t>(status);
    const std::size_t size = message.size() < asteroid::ipc::kPayloadCapacity
        ? message.size() : asteroid::ipc::kPayloadCapacity;
    response.payload_size = static_cast<std::uint32_t>(size);
    std::memcpy(response.payload, message.data(), size);
}

std::string json_quote(const std::string& value) {
    static constexpr char hex[] = "0123456789abcdef";
    std::string result = "\"";
    for (const unsigned char byte : value) {
        if (byte == '"' || byte == '\\') {
            result += '\\';
            result += static_cast<char>(byte);
        } else if (byte < 0x20) {
            result += "\\u00";
            result += hex[byte >> 4];
            result += hex[byte & 0x0f];
        } else {
            result += static_cast<char>(byte);
        }
    }
    result += '"';
    return result;
}

bool request_text(const Request& request, std::string& value) {
    if (request.payload_size == 0 || request.payload_size >= asteroid::ipc::kPayloadCapacity) return false;
    value.assign(request.payload, request.payload_size);
    return value.find('\0') == std::string::npos;
}

bool parse_goal_arguments(const Request& request, std::string& skill_id,
                          std::string& goal_id, std::string& action, bool status_only) {
    std::string value;
    if (!request_text(request, value)) return false;
    const auto first = value.find('|');
    const auto second = first == std::string::npos ? first : value.find('|', first + 1);
    if (first == std::string::npos || (status_only ? second != std::string::npos : second == std::string::npos)) return false;
    skill_id = value.substr(0, first);
    goal_id = value.substr(first + 1, (status_only ? std::string::npos : second - first - 1));
    action = status_only ? std::string{} : value.substr(second + 1);
    auto valid_token = [](const std::string& token, std::size_t limit) {
        return !token.empty() && token.size() <= limit && std::all_of(token.begin(), token.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        });
    };
    return asteroid::skills::valid_skill_id(skill_id) && valid_token(goal_id, 48) &&
           (status_only || valid_token(action, 32));
}

bool parse_goal_json_arguments(const Request& request, std::string& skill_id,
                               std::string& goal_id, std::string& action,
                               std::string& arguments_json, std::string& error) {
    std::string value;
    if (!request_text(request, value)) {
        error = "goal JSON request is empty or contains invalid text";
        return false;
    }
    const auto first = value.find('|');
    const auto second = first == std::string::npos ? first : value.find('|', first + 1);
    const auto third = second == std::string::npos ? second : value.find('|', second + 1);
    if (first == std::string::npos || second == std::string::npos || third == std::string::npos) {
        error = "expected skill_id|goal_id|action|JSON-object";
        return false;
    }
    skill_id = value.substr(0, first);
    goal_id = value.substr(first + 1, second - first - 1);
    action = value.substr(second + 1, third - second - 1);
    arguments_json = value.substr(third + 1);
    auto valid_token = [](const std::string& token, std::size_t limit) {
        return !token.empty() && token.size() <= limit && std::all_of(token.begin(), token.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        });
    };
    const auto first_content = arguments_json.find_first_not_of(" \t\r\n");
    const auto last_content = arguments_json.find_last_not_of(" \t\r\n");
    if (!asteroid::skills::valid_skill_id(skill_id) || !valid_token(goal_id, 48) ||
        !valid_token(action, 32)) {
        error = "goal JSON request has an invalid skill ID, goal ID, or action";
        return false;
    }
    if (first_content == std::string::npos || arguments_json[first_content] != '{' ||
        arguments_json[last_content] != '}') {
        error = "goal arguments must be a JSON object";
        return false;
    }
    return asteroid::json::validate_goal_arguments(arguments_json, error);
}

std::array<unsigned long, 3> version_components(const std::string& value) {
    std::array<unsigned long, 3> result{};
    std::size_t start = 0;
    for (std::size_t index = 0; index < result.size(); ++index) {
        const std::size_t end = value.find('.', start);
        result[index] = std::strtoul(value.substr(start, end == std::string::npos
            ? std::string::npos : end - start).c_str(), nullptr, 10);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return result;
}

void reap_children(std::map<std::string, RunningSkill>& running) {
    for (auto it = running.begin(); it != running.end();) {
        int status = 0;
        const pid_t result = waitpid(it->second.pid, &status, WNOHANG);
        if (result == it->second.pid || (result == -1 && errno == ECHILD)) it = running.erase(it);
        else ++it;
    }
}

bool discover_capabilities(std::vector<asteroid::hardware::Capability>& capabilities,
                            std::string& error) {
    Response response{};
    if (!asteroid::ipc::send_request(Operation::discover_capabilities, {}, response,
                                     asteroid::ipc::kHardwareServiceName)) {
        error = "hardware capability service is unavailable";
        return false;
    }
    if (response.payload_size != sizeof(asteroid::hardware::qnx::CapabilityList)) {
        error = "hardware capability response size is invalid";
        return false;
    }
    asteroid::hardware::qnx::CapabilityList list{};
    std::memcpy(&list, response.payload, sizeof(list));
    if (list.schema_version != 1 || list.count > asteroid::hardware::qnx::kMaximumCapabilities) {
        error = "hardware capability response schema is invalid";
        return false;
    }
    for (std::uint32_t index = 0; index < list.count; ++index) {
        const auto& entry = list.entries[index];
        const void* end = std::memchr(entry.id, '\0', sizeof(entry.id));
        if (end == nullptr || end == entry.id || entry.interface_version == 0) {
            error = "hardware returned a malformed capability";
            return false;
        }
        capabilities.push_back({std::string(entry.id,
            static_cast<const char*>(end) - entry.id), entry.interface_version});
    }
    return true;
}

bool discover_joints(std::vector<std::string>& joints, std::string& error) {
    Response response{};
    if (!asteroid::ipc::send_request(Operation::read_joint_state, {}, response,
                                     asteroid::ipc::kHardwareServiceName)) {
        error = "hardware joint state is unavailable";
        return false;
    }
    if (response.payload_size != sizeof(asteroid::hardware::qnx::JointStatePayload)) {
        error = "hardware joint-state response size is invalid";
        return false;
    }
    asteroid::hardware::qnx::JointStatePayload state{};
    std::memcpy(&state, response.payload, sizeof(state));
    if (state.interface_version != 1 || state.count == 0 ||
        state.count > asteroid::hardware::qnx::kMaximumJoints) {
        error = "hardware joint-state schema is invalid";
        return false;
    }
    std::set<std::string> unique;
    for (std::uint32_t index = 0; index < state.count; ++index) {
        const auto& record = state.joints[index];
        const void* end = std::memchr(record.name, '\0', sizeof(record.name));
        if (end == nullptr || end == record.name) {
            error = "hardware returned a malformed joint name";
            return false;
        }
        std::string name(record.name, static_cast<const char*>(end) - record.name);
        if (!unique.insert(name).second) {
            error = "hardware returned a duplicate joint name";
            return false;
        }
        joints.push_back(std::move(name));
    }
    return true;
}

bool compatible(const Manifest& manifest, const asteroid::security::IdentityPolicy& policy,
                std::string& error) {
    const auto* principal = policy.find_name(manifest.id);
    if (principal == nullptr || !policy.grants_exactly(principal->uid, manifest.permissions)) {
        error = "trusted identity policy must grant exactly the skill's declared permissions";
        return false;
    }
    if (!manifest.required_capabilities.empty()) {
        std::vector<asteroid::hardware::Capability> capabilities;
        if (!discover_capabilities(capabilities, error)) return false;
        for (const auto& required : manifest.required_capabilities) {
            const bool found = std::any_of(capabilities.begin(), capabilities.end(),
                [&](const auto& provided) {
                    return provided.id == required.id &&
                           provided.interface_version == required.interface_version;
                });
            if (!found) {
                error = "missing capability " + required.id + "@" +
                        std::to_string(required.interface_version);
                return false;
            }
        }
    }
    if (!manifest.required_joints.empty()) {
        std::vector<std::string> joints;
        if (!discover_joints(joints, error)) return false;
        for (const auto& required : manifest.required_joints) {
            if (std::find(joints.begin(), joints.end(), required) == joints.end()) {
                error = "missing joint " + required;
                return false;
            }
        }
    }
    return true;
}

bool dependencies_installed(const Manifest& manifest, const fs::path& root,
                            std::string& error) {
    for (const std::string& dependency : manifest.dependencies) {
        const std::size_t at = dependency.rfind('@');
        const fs::path path = root / dependency.substr(0, at) / dependency.substr(at + 1);
        if (!fs::is_directory(path)) {
            error = "missing dependency " + dependency;
            return false;
        }
    }
    return true;
}

bool wait_child_exit(pid_t pid, int& status, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true) {
        const pid_t result = waitpid(pid, &status, WNOHANG);
        if (result == pid || (result == -1 && errno == ECHILD)) return true;
        if (result == -1 && errno != EINTR) return false;
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

bool terminate_child(pid_t pid, int& status) {
    if (wait_child_exit(pid, status, std::chrono::milliseconds(0))) return true;
    if (kill(pid, SIGTERM) == -1 && errno != ESRCH) return false;
    if (wait_child_exit(pid, status, std::chrono::seconds(1))) return true;
    if (kill(pid, SIGKILL) == -1 && errno != ESRCH) return false;
    while (true) {
        const pid_t result = waitpid(pid, &status, 0);
        if (result == pid || (result == -1 && errno == ECHILD)) return true;
        if (result == -1 && errno != EINTR) return false;
    }
}

bool find_package(const fs::path& root, const std::string& selector,
                  fs::path& path, Manifest& manifest, std::string& error) {
    const std::size_t at = selector.rfind('@');
    const std::string id = at == std::string::npos ? selector : selector.substr(0, at);
    if (!asteroid::skills::valid_skill_id(id)) { error = "skill id is invalid"; return false; }
    const fs::path id_path = root / id;
    if (at != std::string::npos) {
        const std::string version = selector.substr(at + 1);
        if (!asteroid::skills::valid_skill_version(version)) {
            error = "skill version selector is invalid";
            return false;
        }
        path = id_path / version;
        if (!asteroid::skills::validate_package(path, manifest, error)) return false;
        if (manifest.id != id || manifest.version != version) {
            error = "package identity does not match its install path";
            return false;
        }
        return true;
    }
    std::error_code ec;
    std::string newest;
    for (fs::directory_iterator it(id_path, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec) || ec) continue;
        Manifest candidate{};
        std::string ignored;
        if (!asteroid::skills::validate_package(it->path(), candidate, ignored) || candidate.id != id) continue;
        if (newest.empty() || version_components(candidate.version) > version_components(newest)) {
            newest = candidate.version;
            path = it->path();
            manifest = std::move(candidate);
        }
    }
    if (ec || newest.empty()) { error = "no installed package matches skill id"; return false; }
    return true;
}

bool package_has_symlinks(const fs::path& path) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_symlink(ec) || ec) return true;
    }
    return static_cast<bool>(ec);
}

bool install_package(const fs::path& source, const fs::path& root,
                     const asteroid::security::IdentityPolicy& policy, std::string& message) {
    Manifest manifest{};
    std::string error;
    if (!asteroid::skills::validate_package(source, manifest, error) ||
        !compatible(manifest, policy, error) || !dependencies_installed(manifest, root, error)) {
        message = error;
        return false;
    }
    const fs::path destination = root / manifest.id / manifest.version;
    if (fs::exists(destination)) { message = "skill version is already installed"; return false; }
    std::error_code ec;
    fs::create_directories(destination.parent_path(), ec);
    if (ec) { message = "could not create skill install directory"; return false; }
    const fs::path staging = destination.string() + ".staging-" + std::to_string(getpid());
    fs::remove_all(staging, ec);
    ec.clear();
    fs::copy(source, staging, fs::copy_options::recursive, ec);
    if (ec || package_has_symlinks(staging)) {
        fs::remove_all(staging, ec);
        message = "package copy failed or contains symbolic links";
        return false;
    }
    fs::rename(staging, destination, ec);
    if (ec) {
        fs::remove_all(staging, ec);
        message = "could not commit skill installation";
        return false;
    }
    message = "installed " + manifest.id + "@" + manifest.version;
    return true;
}

bool start_skill(const std::string& selector, const fs::path& root,
                 const asteroid::security::IdentityPolicy& policy,
                 std::map<std::string, RunningSkill>& running, std::string& message) {
    Manifest manifest{};
    fs::path package;
    std::string error;
    if (!find_package(root, selector, package, manifest, error) ||
        !compatible(manifest, policy, error) || !dependencies_installed(manifest, root, error)) {
        message = error;
        return false;
    }
    if (running.count(manifest.id) != 0) { message = "skill is already running"; return false; }
    const fs::path executable = package / manifest.executable;
    if (access(executable.c_str(), X_OK) != 0) { message = "skill executable is not executable"; return false; }
    const std::string service_name = skill_service_name(manifest.id);
    if (asteroid::ipc::service_available(service_name.c_str())) {
        message = "skill service name is already registered";
        return false;
    }
    std::string executable_string = executable.string();
    const auto* manager_identity = policy.find_name("asteroid.skill-manager");
    if (manager_identity == nullptr) {
        message = "skill manager identity is missing from trusted policy";
        return false;
    }
    std::string manager_uid = std::to_string(manager_identity->uid);
    char* child_argv[] = {executable_string.data(), const_cast<char*>(service_name.c_str()),
                          manager_uid.data(), nullptr};
    const auto* identity = policy.find_name(manifest.id);
    if (identity == nullptr) {
        message = "skill identity is missing from trusted policy";
        return false;
    }
    posix_spawnattr_t attributes{};
    if (posix_spawnattr_init(&attributes) != 0) {
        message = "could not initialize skill spawn attributes";
        return false;
    }
    if (posix_spawnattr_setxflags(&attributes, POSIX_SPAWN_SETCRED) != 0 ||
        posix_spawnattr_setcred(&attributes, identity->uid, identity->gid) != 0) {
        posix_spawnattr_destroy(&attributes);
        message = "could not configure skill process credentials";
        return false;
    }
    pid_t pid = -1;
    const int spawn_result = posix_spawn(&pid, executable_string.c_str(), nullptr, &attributes,
                                         child_argv, environ);
    posix_spawnattr_destroy(&attributes);
    if (spawn_result != 0) { message = "could not spawn skill process"; return false; }
    const auto deadline = std::chrono::steady_clock::now() + kStartupTimeout;
    bool healthy = false;
    bool exited = false;
    while (std::chrono::steady_clock::now() < deadline) {
        int child_status = 0;
        const pid_t waited = waitpid(pid, &child_status, WNOHANG);
        if (waited == pid || (waited == -1 && errno == ECHILD)) { exited = true; break; }
        Response response{};
        if (asteroid::ipc::service_available(service_name.c_str()) &&
            asteroid::ipc::send_request(Operation::health, {}, response, service_name.c_str()) &&
            response.service_pid == static_cast<std::uint32_t>(pid)) {
            healthy = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (!healthy) {
        if (!exited) {
            int ignored = 0;
            if (!terminate_child(pid, ignored)) {
                message = "skill failed startup and could not be reaped after SIGKILL";
                return false;
            }
        }
        message = "skill failed to register healthy service within five seconds";
        return false;
    }
    running.emplace(manifest.id, RunningSkill{pid, service_name, package.string()});
    message = "started " + manifest.id + "@" + manifest.version + " pid=" + std::to_string(pid);
    return true;
}

bool stop_skill(const std::string& id, std::map<std::string, RunningSkill>& running,
                std::string& message) {
    const auto at = id.rfind('@');
    const std::string skill_id = at == std::string::npos ? id : id.substr(0, at);
    auto found = running.find(skill_id);
    if (found == running.end()) { message = "skill is not running"; return false; }
    Response response{};
    int status = 0;
    const bool shutdown_requested = asteroid::ipc::send_request(
        Operation::shutdown, {}, response, found->second.service_name.c_str());
    if (shutdown_requested && wait_child_exit(found->second.pid, status, kStartupTimeout)) {
        message = "stopped " + skill_id;
        running.erase(found);
        return true;
    }
    if (!terminate_child(found->second.pid, status)) {
        message = "skill did not stop and could not be reaped after SIGKILL";
        return false;
    }
    message = shutdown_requested
        ? "skill ignored controlled shutdown; stopped after SIGTERM/SIGKILL escalation"
        : "controlled shutdown was unavailable; stopped after SIGTERM/SIGKILL escalation";
    running.erase(found);
    return false;
}

std::string list_skills(const fs::path& root, const std::map<std::string, RunningSkill>& running) {
    std::string result;
    std::error_code ec;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec) || ec) continue;
        for (fs::directory_iterator version(it->path(), ec), version_end; !ec && version != version_end; version.increment(ec)) {
            if (!version->is_directory(ec) || ec) continue;
            Manifest manifest{};
            std::string error;
            if (!asteroid::skills::validate_package(version->path(), manifest, error)) continue;
            if (!result.empty()) result += '\n';
            result += manifest.id + "@" + manifest.version + " " + manifest.description +
                      (running.count(manifest.id) ? " [running]" : " [installed]");
            if (result.size() > 450) { result += "\n..."; return result; }
        }
    }
    if (result.empty()) result = ec ? "could not read skill registry" : "no installed skills";
    return result;
}

bool goal_catalog(const asteroid::security::IdentityPolicy& policy,
                  const std::map<std::string, RunningSkill>& running,
                  const std::string& after_skill_id,
                  std::string& catalog, std::string& error) {
    std::vector<std::pair<std::string, std::string>> entries;
    auto item = after_skill_id.empty() ? running.begin() : running.upper_bound(after_skill_id);
    for (; item != running.end(); ++item) {
        Manifest manifest{};
        if (!asteroid::skills::load_manifest(item->second.package_path, manifest, error)) return false;
        if ((manifest.goal_api_version != 1 && manifest.goal_api_version != 2) ||
            manifest.goal_actions.empty()) continue;
        if (!compatible(manifest, policy, error)) {
            if (error.rfind("missing capability ", 0) == 0 ||
                error.rfind("missing joint ", 0) == 0) continue;
            return false;
        }
        std::string entry = "{\"id\":\"" + manifest.id + "\",\"version\":\"" +
            manifest.version + "\",\"goal_api_version\":" +
            std::to_string(manifest.goal_api_version) + ",\"actions\":[";
        for (std::size_t index = 0; index < manifest.goal_actions.size(); ++index) {
            if (index != 0) entry += ',';
            entry += "\"" + manifest.goal_actions[index] + "\"";
        }
        entry += "],\"goal_schema_json\":" + json_quote(manifest.goal_schema_json) +
            ",\"required_capabilities\":[";
        for (std::size_t index = 0; index < manifest.required_capabilities.size(); ++index) {
            if (index != 0) entry += ',';
            const auto& capability = manifest.required_capabilities[index];
            entry += "\"" + capability.id + "@" +
                std::to_string(capability.interface_version) + "\"";
        }
        entry += "],\"required_joints\":[";
        for (std::size_t index = 0; index < manifest.required_joints.size(); ++index) {
            if (index != 0) entry += ',';
            entry += "\"" + manifest.required_joints[index] + "\"";
        }
        entry += "]}";
        if (entry.size() + 112 > asteroid::ipc::kPayloadCapacity) {
            error = "a goal catalog skill entry exceeds IPC capacity";
            return false;
        }
        entries.emplace_back(manifest.id, std::move(entry));
    }

    catalog = "{\"schema_version\":1,\"skills\":[";
    std::string next_after;
    bool first = true;
    for (const auto& entry : entries) {
        const std::size_t addition = (first ? 0 : 1) + entry.second.size();
        // Reserve enough space for the maximum skill ID plus the cursor envelope.
        if (catalog.size() + addition + 96 > asteroid::ipc::kPayloadCapacity) break;
        if (!first) catalog += ',';
        catalog += entry.second;
        next_after = entry.first;
        first = false;
    }
    const bool has_more = std::any_of(entries.begin(), entries.end(), [&](const auto& entry) {
        return !next_after.empty() && entry.first > next_after;
    });
    catalog += "],\"next_after\":";
    catalog += has_more ? ("\"" + next_after + "\"") : "null";
    catalog += '}';
    if (catalog.size() > asteroid::ipc::kPayloadCapacity) {
        error = "goal catalog page exceeds IPC capacity";
        return false;
    }
    return true;
}

bool remove_skill(const std::string& selector, const fs::path& root,
                  const std::map<std::string, RunningSkill>& running, std::string& message) {
    const auto at = selector.rfind('@');
    const std::string id = at == std::string::npos ? selector : selector.substr(0, at);
    if (!asteroid::skills::valid_skill_id(id)) { message = "skill id is invalid"; return false; }
    if (running.count(id)) { message = "stop the skill before removing it"; return false; }
    fs::path path;
    Manifest manifest{};
    std::string error;
    if (!find_package(root, selector, path, manifest, error)) { message = error; return false; }
    const std::string dependency_token = manifest.id + "@" + manifest.version;
    std::error_code scan_error;
    for (fs::directory_iterator ids(root, scan_error), ids_end;
         !scan_error && ids != ids_end; ids.increment(scan_error)) {
        if (!ids->is_directory(scan_error) || scan_error) continue;
        for (fs::directory_iterator versions(ids->path(), scan_error), versions_end;
             !scan_error && versions != versions_end; versions.increment(scan_error)) {
            if (!versions->is_directory(scan_error) || scan_error) continue;
            Manifest installed{};
            std::string ignored;
            if (!asteroid::skills::load_manifest(versions->path(), installed, ignored)) continue;
            if (installed.id == manifest.id && installed.version == manifest.version) continue;
            if (std::find(installed.dependencies.begin(), installed.dependencies.end(),
                          dependency_token) != installed.dependencies.end()) {
                message = "package is required by " + installed.id + "@" + installed.version;
                return false;
            }
        }
    }
    if (scan_error) { message = "could not inspect installed dependencies"; return false; }
    std::error_code ec;
    fs::remove_all(path, ec);
    if (ec) { message = "could not remove installed package"; return false; }
    const fs::path parent = path.parent_path();
    if (fs::is_empty(parent, ec)) fs::remove(parent, ec);
    message = "removed " + manifest.id + "@" + manifest.version;
    return true;
}

bool control_authorized(const _msg_info& info,
                        const asteroid::security::IdentityPolicy& policy) {
    struct _client_info client{};
    return ConnectClientInfo(info.scoid, &client, 0) == 0 &&
           client.nd == ND_LOCAL_NODE && policy.has_permission(client.cred.euid, "skill.manage");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 5 || std::strcmp(argv[1], "--root") != 0 ||
        std::strcmp(argv[3], "--identity-policy") != 0) {
        asteroid::log(asteroid::LogLevel::error, "skill-manager",
                      "usage: asteroid_skill_manager --root <directory> --identity-policy <path>");
        return EXIT_FAILURE;
    }
    const fs::path root = argv[2];
    asteroid::security::IdentityPolicy identity_policy{};
    std::string policy_error;
    if (!identity_policy.load(argv[4], policy_error) ||
        !identity_policy.has_permission(geteuid(), "skill.manage") ||
        identity_policy.find_uid(geteuid()) == nullptr ||
        identity_policy.find_uid(geteuid())->name != "asteroid.skill-manager") {
        asteroid::log(asteroid::LogLevel::error, "skill-manager",
                      policy_error.empty() ? "manager UID lacks skill.manage" : policy_error);
        return EXIT_FAILURE;
    }
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec || fs::is_symlink(root, ec)) {
        asteroid::log(asteroid::LogLevel::error, "skill-manager", "skill root is unavailable or a symlink");
        return EXIT_FAILURE;
    }
    name_attach_t* attachment = name_attach(nullptr, asteroid::ipc::kSkillManagerServiceName, 0);
    if (attachment == nullptr) {
        asteroid::log(asteroid::LogLevel::error, "skill-manager", "name_attach failed");
        return EXIT_FAILURE;
    }
    asteroid::log(asteroid::LogLevel::info, "skill-manager", "registered asteroid-skill-manager");
    std::map<std::string, RunningSkill> running;
    bool keep_running = true;
    while (keep_running) {
        reap_children(running);
        ReceiveBuffer received{};
        _msg_info info{};
        const rcvid_t rcvid = MsgReceive(attachment->chid, &received, sizeof(received), &info);
        if (rcvid == -1) {
            if (errno == EINTR) continue;
            name_detach(attachment, 0);
            return EXIT_FAILURE;
        }
        if (rcvid == 0) {
            if (received.pulse.code == _PULSE_CODE_DISCONNECT) ConnectDetach(received.pulse.scoid);
            continue;
        }
        const Request& request = received.request;
        Response response{};
        response.protocol_version = asteroid::ipc::kProtocolVersion;
        response.status = static_cast<std::uint32_t>(Status::ok);
        response.request_id = request.request_id;
        response.service_pid = static_cast<std::uint32_t>(getpid());
        if (info.msglen != sizeof(request) || request.payload_size > sizeof(request.payload) ||
            request.protocol_version != asteroid::ipc::kProtocolVersion) {
            set_response(response, Status::invalid_message, "invalid request envelope");
        } else if (request.operation == static_cast<std::uint32_t>(Operation::health)) {
            set_response(response, Status::ok, "healthy");
        } else if (request.operation == static_cast<std::uint32_t>(Operation::shutdown)) {
            if (!control_authorized(info, identity_policy)) {
                set_response(response, Status::unauthorized, "caller may not stop skill manager");
            } else {
                set_response(response, Status::ok, "stopping");
                keep_running = false;
            }
        } else if (request.operation == static_cast<std::uint32_t>(Operation::skill_list)) {
            if (request.payload_size != 0) set_response(response, Status::invalid_message, "list takes no payload");
            else set_response(response, Status::ok, list_skills(root, running));
        } else if (request.operation == static_cast<std::uint32_t>(Operation::skill_goal_catalog)) {
            std::string after_skill_id;
            if (request.payload_size != 0 && !request_text(request, after_skill_id)) {
                set_response(response, Status::invalid_message, "catalog cursor is invalid");
            } else if (!after_skill_id.empty() && !asteroid::skills::valid_skill_id(after_skill_id)) {
                set_response(response, Status::invalid_message, "catalog cursor must be a skill ID");
            } else if (!control_authorized(info, identity_policy)) {
                set_response(response, Status::unauthorized, "caller may not read goal catalog");
            } else {
                std::string catalog, error;
                if (goal_catalog(identity_policy, running, after_skill_id, catalog, error))
                    set_response(response, Status::ok, catalog);
                else
                    set_response(response, Status::service_unavailable, error);
            }
        } else if (!control_authorized(info, identity_policy)) {
            set_response(response, Status::unauthorized, "caller may not manage skills");
        } else {
            std::string argument;
            std::string message;
            bool success = false;
            const auto operation = static_cast<Operation>(request.operation);
            if (operation == Operation::skill_install) {
                if (!request_text(request, argument)) message = "install requires a package directory path";
                else success = install_package(argument, root, identity_policy, message);
            } else if (operation == Operation::skill_remove || operation == Operation::skill_start ||
                       operation == Operation::skill_stop || operation == Operation::skill_status) {
                if (!request_text(request, argument)) message = "operation requires a skill id or id@version";
                else if (operation == Operation::skill_remove) success = remove_skill(argument, root, running, message);
                else if (operation == Operation::skill_start) success = start_skill(
                    argument, root, identity_policy, running, message);
                else if (operation == Operation::skill_stop) success = stop_skill(argument, running, message);
                else {
                    const auto at = argument.rfind('@');
                    const std::string id = at == std::string::npos ? argument : argument.substr(0, at);
                    const auto item = running.find(id);
                    if (item != running.end()) { message = "running pid=" + std::to_string(item->second.pid); success = true; }
                    else {
                        Manifest manifest{}; fs::path path;
                        success = find_package(root, argument, path, manifest, message);
                        if (success) message = "installed";
                    }
                }
            } else if (operation == Operation::skill_goal_dispatch ||
                       operation == Operation::skill_goal_dispatch_json ||
                       operation == Operation::skill_goal_status) {
                std::string skill_id, goal_id, action;
                const bool status_only = operation == Operation::skill_goal_status;
                std::string arguments_json;
                std::string parse_error;
                const bool json_goal = operation == Operation::skill_goal_dispatch_json;
                const bool parsed = json_goal
                    ? parse_goal_json_arguments(request, skill_id, goal_id, action, arguments_json, parse_error)
                    : parse_goal_arguments(request, skill_id, goal_id, action, status_only);
                if (!parsed) {
                    message = status_only ? "expected skill_id|goal_id" : json_goal
                        ? parse_error : "expected skill_id|goal_id|action";
                } else {
                    const auto child = running.find(skill_id);
                    if (child == running.end()) message = "goal skill is not running";
                    else {
                        Manifest manifest{};
                        std::string error;
                        if (!asteroid::skills::load_manifest(child->second.package_path, manifest, error) ||
                            (status_only ? (manifest.goal_api_version != 1 && manifest.goal_api_version != 2)
                                         : manifest.goal_api_version != (json_goal ? 2u : 1u))) {
                            message = json_goal ? "skill does not declare goal_api_version=2"
                                                : "skill does not declare goal_api_version=1";
                        } else {
                            if (!status_only && std::find(manifest.goal_actions.begin(),
                                    manifest.goal_actions.end(), action) == manifest.goal_actions.end()) {
                                message = "skill does not declare goal action " + action;
                            } else {
                                const Operation child_operation = status_only ? Operation::skill_query_goal :
                                    json_goal ? Operation::skill_execute_goal_json : Operation::skill_execute_goal;
                                const std::string child_payload = status_only ? goal_id : json_goal
                                    ? goal_id + "|" + action + "|" + arguments_json
                                    : goal_id + "|" + action;
                                Response child_response{};
                                success = asteroid::ipc::send_request(child_operation, child_payload,
                                    child_response, child->second.service_name.c_str()) &&
                                    child_response.status == static_cast<std::uint32_t>(Status::ok);
                                message = success ? std::string(child_response.payload, child_response.payload_size)
                                                  : "skill goal endpoint rejected the request";
                            }
                        }
                    }
                }
            } else {
                message = "unsupported skill manager operation";
            }
            set_response(response, success ? Status::ok : Status::invalid_message, message);
        }
        if (MsgReply(rcvid, EOK, &response, sizeof(response)) == -1) {
            asteroid::log(asteroid::LogLevel::warning, "skill-manager", "MsgReply failed");
        }
    }
    while (!running.empty()) {
        const std::string id = running.begin()->first;
        std::string ignored;
        if (!stop_skill(id, running, ignored)) {
            const auto leftover = running.find(id);
            if (leftover != running.end()) {
                int status = 0;
                if (!terminate_child(leftover->second.pid, status)) {
                    asteroid::log(asteroid::LogLevel::error, "skill-manager",
                                  "could not terminate and reap a skill child after SIGKILL");
                    name_detach(attachment, 0);
                    return EXIT_FAILURE;
                }
                running.erase(leftover);
            }
        }
    }
    name_detach(attachment, 0);
    asteroid::log(asteroid::LogLevel::info, "skill-manager", "stopped");
    return EXIT_SUCCESS;
}
