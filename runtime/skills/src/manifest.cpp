#include "asteroid/skills/manifest.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace asteroid::skills {
namespace {

std::string trim(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
}

bool valid_semver(const std::string& value) {
    unsigned components = 0;
    std::size_t start = 0;
    while (start < value.size()) {
        const std::size_t end = value.find('.', start);
        const std::string part = value.substr(start, end == std::string::npos
            ? std::string::npos : end - start);
        if (part.empty() || (part.size() > 1 && part[0] == '0')) return false;
        for (const char ch : part) if (ch < '0' || ch > '9') return false;
        char* parse_end = nullptr;
        const unsigned long number = std::strtoul(part.c_str(), &parse_end, 10);
        if (parse_end == part.c_str() || *parse_end != '\0' || number > 65535) return false;
        ++components;
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return components == 3;
}

std::array<unsigned long, 3> version_components(const std::string& value) {
    std::array<unsigned long, 3> result{};
    std::istringstream input(value);
    std::string part;
    for (std::size_t index = 0; index < result.size(); ++index) {
        std::getline(input, part, '.');
        result[index] = std::strtoul(part.c_str(), nullptr, 10);
    }
    return result;
}

bool valid_token(const std::string& value) {
    if (value.empty() || value.size() > 64) return false;
    return std::all_of(value.begin(), value.end(), [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
               ch == '.' || ch == '_' || ch == '-';
    });
}

bool valid_relative_path(const std::string& value) {
    const std::filesystem::path path(value);
    if (value.empty() || path.is_absolute()) return false;
    for (const auto& component : path) {
        if (component == ".." || component == "." || component.empty()) return false;
    }
    return true;
}

bool add_unique(std::set<std::string>& values, const std::string& value) {
    return values.insert(value).second;
}

bool parse_uint(const std::string& value, std::uint32_t& result) {
    if (value.empty()) return false;
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(value.c_str(), &end, 10);
    if (end == value.c_str() || *end != '\0' || parsed > 1000000) return false;
    result = static_cast<std::uint32_t>(parsed);
    return true;
}

}  // namespace

bool valid_skill_id(const std::string& id) {
    if (id.empty() || id.size() > 24 || id.front() < 'a' || id.front() > 'z') return false;
    return std::all_of(id.begin(), id.end(), [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '-';
    });
}

bool valid_skill_version(const std::string& version) {
    return valid_semver(version);
}

bool load_manifest(const std::filesystem::path& package_path, Manifest& manifest,
                   std::string& error) {
    std::ifstream input(package_path / "skill.manifest");
    if (!input) { error = "skill.manifest is missing or unreadable"; return false; }

    std::set<std::string> singleton_fields;
    std::set<std::string> requirement_ids;
    std::set<std::string> required_joint_names;
    std::set<std::string> permissions;
    std::set<std::string> dependencies;
    std::set<std::string> safety_requirements;
    std::set<std::string> goal_actions;
    bool schema = false, id = false, version = false, description = false;
    bool executable = false, runtime_min = false, runtime_max = false;
    bool memory = false, cpu = false;
    std::string line;
    std::size_t line_number = 0;
    while (std::getline(input, line)) {
        ++line_number;
        if (line.size() > 4096 || line_number > 256) {
            error = "manifest exceeds line or file limits";
            return false;
        }
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const auto equal = line.find('=');
        if (equal == std::string::npos) {
            error = "manifest line " + std::to_string(line_number) + " has no '='";
            return false;
        }
        const std::string key = trim(line.substr(0, equal));
        const std::string value = trim(line.substr(equal + 1));
        const bool repeated = key == "required_capability" || key == "required_joint" ||
                              key == "permission" ||
                              key == "dependency" || key == "safety_requirement" ||
                              key == "goal_action";
        if (!repeated && !add_unique(singleton_fields, key)) {
            error = "duplicate manifest key: " + key;
            return false;
        }
        std::uint32_t parsed = 0;
        if (key == "schema_version") {
            if (!parse_uint(value, parsed) || parsed != 1) { error = "unsupported schema_version"; return false; }
            manifest.schema_version = parsed; schema = true;
        } else if (key == "id") {
            if (!valid_skill_id(value)) { error = "invalid skill id"; return false; }
            manifest.id = value; id = true;
        } else if (key == "version") {
            if (!valid_semver(value)) { error = "version must be numeric semantic version"; return false; }
            manifest.version = value; version = true;
        } else if (key == "description") {
            if (value.empty() || value.size() > 256) { error = "description is empty or too long"; return false; }
            manifest.description = value; description = true;
        } else if (key == "executable") {
            if (!valid_relative_path(value)) { error = "executable must be a safe relative path"; return false; }
            manifest.executable = value; executable = true;
        } else if (key == "runtime_min_version") {
            if (!valid_semver(value)) { error = "runtime_min_version is invalid"; return false; }
            manifest.runtime_min_version = value; runtime_min = true;
        } else if (key == "runtime_max_version") {
            if (!valid_semver(value)) { error = "runtime_max_version is invalid"; return false; }
            manifest.runtime_max_version = value; runtime_max = true;
        } else if (key == "memory_limit_mb") {
            if (!parse_uint(value, parsed) || parsed == 0) { error = "memory_limit_mb is invalid"; return false; }
            manifest.memory_limit_mb = parsed; memory = true;
        } else if (key == "cpu_limit_percent") {
            if (!parse_uint(value, parsed) || parsed == 0 || parsed > 100) { error = "cpu_limit_percent is invalid"; return false; }
            manifest.cpu_limit_percent = parsed; cpu = true;
        } else if (key == "goal_api_version") {
            if (!parse_uint(value, parsed) || (parsed != 1 && parsed != 2)) { error = "unsupported goal_api_version"; return false; }
            manifest.goal_api_version = parsed;
        } else if (key == "goal_action") {
            if (!valid_token(value) || value.size() > 32 || !goal_actions.insert(value).second) {
                error = "goal_action is invalid or duplicated";
                return false;
            }
            manifest.goal_actions.push_back(value);
        } else if (key == "goal_schema_json") {
            if (value.size() < 2 || value.size() > 300 || value.front() != '{' || value.back() != '}') {
                error = "goal_schema_json must be a bounded JSON object";
                return false;
            }
            manifest.goal_schema_json = value;
        } else if (key == "required_capability") {
            const auto at = value.rfind('@');
            std::uint32_t interface_version = 0;
            if (at == std::string::npos || !valid_token(value.substr(0, at)) ||
                !parse_uint(value.substr(at + 1), interface_version) || interface_version == 0 ||
                !requirement_ids.insert(value.substr(0, at)).second) {
                error = "required_capability must be a unique id@version";
                return false;
            }
            manifest.required_capabilities.push_back({value.substr(0, at), interface_version});
        } else if (key == "required_joint") {
            if (value.empty() || value.front() < 'a' || value.front() > 'z' ||
                !valid_token(value) || !required_joint_names.insert(value).second) {
                error = "required_joint must be a unique joint identifier";
                return false;
            }
            manifest.required_joints.push_back(value);
        } else if (key == "permission") {
            if (!valid_token(value) || !permissions.insert(value).second) { error = "permission is invalid or duplicated"; return false; }
            manifest.permissions.push_back(value);
        } else if (key == "dependency") {
            const auto at = value.rfind('@');
            if (at == std::string::npos || !valid_skill_id(value.substr(0, at)) ||
                !valid_semver(value.substr(at + 1)) || !dependencies.insert(value).second) {
                error = "dependency must be a unique skill.id@version";
                return false;
            }
            manifest.dependencies.push_back(value);
        } else if (key == "safety_requirement") {
            if (!valid_token(value) || !safety_requirements.insert(value).second) { error = "safety_requirement is invalid or duplicated"; return false; }
            manifest.safety_requirements.push_back(value);
        } else {
            error = "unknown manifest key: " + key;
            return false;
        }
    }
    if (!input.eof() || !schema || !id || !version || !description || !executable ||
        !runtime_min || !runtime_max || !memory || !cpu || safety_requirements.empty()) {
        error = "manifest lacks a required field or could not be read";
        return false;
    }
    if ((!manifest.goal_actions.empty() && manifest.goal_api_version == 0) ||
        (manifest.goal_api_version != 0 && manifest.goal_actions.empty())) {
        error = "goal_api_version 1 or 2 requires one or more goal_action declarations";
        return false;
    }
    if (!manifest.required_joints.empty() &&
        std::none_of(manifest.required_capabilities.begin(), manifest.required_capabilities.end(),
            [](const CapabilityRequirement& requirement) {
                return requirement.id == "joint_state_feedback" &&
                       requirement.interface_version == 1;
            })) {
        error = "required_joint declarations require joint_state_feedback@1";
        return false;
    }
    if ((manifest.goal_api_version == 2 && manifest.goal_schema_json.empty()) ||
        (manifest.goal_api_version != 2 && !manifest.goal_schema_json.empty())) {
        error = "goal_api_version=2 requires goal_schema_json; other versions must omit it";
        return false;
    }
    const auto minimum = version_components(manifest.runtime_min_version);
    const auto maximum = version_components(manifest.runtime_max_version);
    const auto current = version_components("0.1.0");
    if (minimum > current || maximum < current || minimum > maximum) {
        error = "skill does not support Asteroid runtime 0.1.0";
        return false;
    }
    return true;
}

bool validate_package(const std::filesystem::path& package_path, Manifest& manifest,
                      std::string& error) {
    std::error_code ec;
    if (std::filesystem::is_symlink(package_path, ec) || ec) {
        error = "package path must not be a symbolic link";
        return false;
    }
    if (!std::filesystem::is_directory(package_path, ec) || ec) {
        error = "package path is not a directory";
        return false;
    }
    for (std::filesystem::recursive_directory_iterator it(package_path, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (it->is_symlink(ec) || ec) {
            error = "skill packages may not contain symbolic links";
            return false;
        }
    }
    if (ec) { error = "could not inspect package contents"; return false; }
    if (!load_manifest(package_path, manifest, error)) return false;
    const auto executable = package_path / manifest.executable;
    const auto canonical_package = std::filesystem::canonical(package_path, ec);
    if (ec) { error = "could not resolve package path"; return false; }
    const auto canonical_executable = std::filesystem::canonical(executable, ec);
    if (ec || !std::filesystem::is_regular_file(canonical_executable, ec) || ec) {
        error = "declared executable is missing or not a regular file";
        return false;
    }
    auto relative = std::filesystem::relative(canonical_executable, canonical_package, ec);
    if (ec || relative.empty() || *relative.begin() == ".." || access(canonical_executable.c_str(), X_OK) != 0) {
        error = "declared executable escapes package or is not executable";
        return false;
    }
    return true;
}

}  // namespace asteroid::skills
