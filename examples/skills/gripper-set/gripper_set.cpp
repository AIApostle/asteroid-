#include "asteroid/hardware/qnx_payloads.hpp"
#include "asteroid/ipc/protocol.hpp"
#include "asteroid/ipc/qnx_client.hpp"
#include "asteroid/json.hpp"
#include "asteroid/safety/qnx_payloads.hpp"

#include <atomic>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

namespace {
union ReceiveBuffer { asteroid::ipc::Request request; _pulse pulse; };

bool valid_goal_id(const std::string& value) {
    return !value.empty() && value.size() <= 48 &&
        ((value.front() >= 'a' && value.front() <= 'z') ||
         (value.front() >= '0' && value.front() <= '9')) &&
        std::all_of(value.begin(), value.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                   c == '.' || c == '_' || c == '-';
        });
}

bool reference_profile_is_simulation(const char* path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    input.seekg(0, std::ios::end);
    const std::streamoff size = input.tellg();
    if (size <= 0 || size > 1024 * 1024) return false;
    input.seekg(0, std::ios::beg);
    std::string contents(static_cast<std::size_t>(size), '\0');
    if (!input.read(contents.data(), static_cast<std::streamsize>(size))) return false;
    asteroid::json::RobotProfileContract profile{};
    std::string error;
    return asteroid::json::read_robot_profile(contents, profile, error) &&
           profile.robot_id == "unitree.h1.reference" &&
           profile.adapter_id == "mujoco.tcp";
}

std::uint64_t now_ns() {
    timespec now{};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
    return static_cast<std::uint64_t>(now.tv_sec) * 1'000'000'000ULL + now.tv_nsec;
}

bool parse_arguments(const std::string& json, double& opening, std::uint32_t& duration_ms) {
    std::string error;
    if (!asteroid::json::validate_goal_arguments(json, error)) return false;
    std::size_t pos = 0;
    auto ws = [&] { while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' ||
        json[pos] == '\r' || json[pos] == '\n')) ++pos; };
    auto take = [&](char c) { ws(); if (pos >= json.size() || json[pos] != c) return false; ++pos; return true; };
    auto number = [&](double& value) {
        ws(); const char* begin = json.c_str() + pos; char* end = nullptr;
        errno = 0; value = std::strtod(begin, &end);
        if (errno != 0 || end == begin || !std::isfinite(value)) return false;
        pos += static_cast<std::size_t>(end - begin); return true;
    };
    if (!take('{')) return false;
    ws();
    if (json.compare(pos, 16, "\"opening_meters\"") == 0) {
        pos += 16;
        if (!take(':') || !number(opening) || !take(',') || !take('"')) return false;
        if (json.compare(pos - 1, 1, "\"") != 0 || json.compare(pos, 12, "duration_ms\"") != 0) return false;
        pos += 12;
    } else if (json.compare(pos, 13, "\"duration_ms\"") == 0) {
        pos += 13;
        double duration = 0;
        if (!take(':') || !number(duration) || std::floor(duration) != duration ||
            duration < 100 || duration > 60000 || !take(',') || !take('"')) return false;
        duration_ms = static_cast<std::uint32_t>(duration);
        if (json.compare(pos - 1, 1, "\"") != 0 || json.compare(pos, 15, "opening_meters\"") != 0) return false;
        pos += 15;
        if (!take(':') || !number(opening)) return false;
        return take('}') && (ws(), pos == json.size());
    } else return false;
    if (!take(':')) return false;
    double duration = 0;
    if (!number(duration) || std::floor(duration) != duration || duration < 100 ||
        duration > 60000) return false;
    duration_ms = static_cast<std::uint32_t>(duration);
    return take('}') && (ws(), pos == json.size());
}

bool execute_gripper(const std::atomic<bool>& stopping, double opening,
                     std::uint32_t duration_ms, std::uint64_t request_id) {
    asteroid::safety::qnx::GripperRequestPayload request{};
    request.interface_version = 1;
    request.request_id = request_id;
    request.created_time_monotonic_ns = now_ns();
    request.trajectory_duration_ns = static_cast<std::uint64_t>(duration_ms) * 1'000'000ULL;
    request.target_opening_meters = opening;
    if (request.created_time_monotonic_ns == 0) return false;
    const std::string_view wire(reinterpret_cast<const char*>(&request), sizeof(request));
    asteroid::ipc::Response response{};
    if (!asteroid::ipc::send_request(asteroid::ipc::Operation::validate_gripper, wire, response,
                                     asteroid::ipc::kSafetyServiceName) ||
        response.payload_size != sizeof(asteroid::safety::qnx::ValidationResultPayload)) return false;
    asteroid::safety::qnx::ValidationResultPayload result{};
    std::memcpy(&result, response.payload, sizeof(result));
    if (result.rejection_code != 0) {
        std::cerr << "gripper-set: Safety rejected request: " << result.detail << '\n';
        return false;
    }
    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::milliseconds(duration_ms + 5000);
    unsigned reached = 0;
    while (!stopping.load() && std::chrono::steady_clock::now() < deadline) {
        asteroid::hardware::qnx::GripperStatePayload state{};
        if (!asteroid::ipc::send_request(asteroid::ipc::Operation::read_gripper_state, {},
                                         response, asteroid::ipc::kHardwareServiceName) ||
            response.payload_size != sizeof(state)) return false;
        std::memcpy(&state, response.payload, sizeof(state));
        if (state.interface_version != 1 || !std::isfinite(state.opening_meters)) return false;
        reached = std::abs(state.opening_meters - opening) <= 0.002 ? reached + 1 : 0;
        if (reached >= 3) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    std::cerr << "gripper-set: opening target did not settle\n";
    return false;
}
} // namespace

int main(int argc, char** argv) {
    char* end = nullptr;
    const unsigned long manager_uid_value = argc >= 3 ? std::strtoul(argv[2], &end, 10) : 0;
#if defined(ASTEROID_BUILTIN_ACTION_SERVICE)
    constexpr int kExpectedArgc = 4;
#else
    constexpr int kExpectedArgc = 3;
#endif
    if (argc != kExpectedArgc || argv[1][0] == '\0' || end == argv[2] || *end != '\0' ||
        manager_uid_value > static_cast<unsigned long>(std::numeric_limits<uid_t>::max())) {
        std::cerr << "gripper-set: expected service name and trusted manager UID\n";
        return EXIT_FAILURE;
    }
#if defined(ASTEROID_BUILTIN_ACTION_SERVICE)
    if (!reference_profile_is_simulation(argv[3])) {
        std::cerr << "gripper-set: built-in action is restricted to the H1 MuJoCo profile\n";
        return EXIT_FAILURE;
    }
#endif
    const uid_t manager_uid = static_cast<uid_t>(manager_uid_value);
    name_attach_t* attachment = name_attach(nullptr, argv[1], 0);
    if (attachment == nullptr) return EXIT_FAILURE;
    std::atomic<bool> stopping{false};
    std::atomic<int> goal_state{0};
    std::string active_goal;
    std::thread worker;
    bool running = true;
    while (running) {
        ReceiveBuffer received{};
        _msg_info info{};
        const rcvid_t rcvid = MsgReceive(attachment->chid, &received, sizeof(received), &info);
        if (rcvid == -1) {
            if (errno == EINTR) continue;
            stopping = true;
            break;
        }
        if (rcvid == 0) {
            if (received.pulse.code == _PULSE_CODE_DISCONNECT)
                ConnectDetach(received.pulse.scoid);
            continue;
        }
        const auto& request = received.request;
        asteroid::ipc::Response response{};
        response.protocol_version = asteroid::ipc::kProtocolVersion;
        response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::ok);
        response.request_id = request.request_id;
        response.service_pid = static_cast<std::uint32_t>(getpid());
        if (info.msglen != sizeof(request) || request.payload_size > sizeof(request.payload)) {
            response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::invalid_message);
        } else if (request.protocol_version != asteroid::ipc::kProtocolVersion) {
            response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::unsupported_version);
        } else if (request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::health)) {
            constexpr char healthy[] = "healthy";
            response.payload_size = sizeof(healthy) - 1;
            std::memcpy(response.payload, healthy, sizeof(healthy) - 1);
        } else if (request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::shutdown)) {
            struct _client_info client{};
            if (request.payload_size != 0 || ConnectClientInfo(info.scoid, &client, 0) != 0 ||
                client.nd != ND_LOCAL_NODE || client.cred.euid != manager_uid) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::unauthorized);
            } else {
                stopping = true;
                running = false;
                constexpr char msg[] = "stopping";
                response.payload_size = sizeof(msg) - 1;
                std::memcpy(response.payload, msg, sizeof(msg) - 1);
            }
        } else if (request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::skill_execute_goal_json) ||
                   request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::action_execute_json)) {
            struct _client_info client{};
            const bool authorized = ConnectClientInfo(info.scoid, &client, 0) == 0 &&
                client.nd == ND_LOCAL_NODE && client.cred.euid == manager_uid;
            const std::string payload(request.payload, request.payload_size);
            const bool action_api = request.operation == static_cast<std::uint32_t>(
                asteroid::ipc::Operation::action_execute_json);
            const auto first = payload.find('|');
            const auto second = first == std::string::npos ? first : payload.find('|', first + 1);
            double opening = 0;
            std::uint32_t duration = 0;
            const std::string goal_id = first == std::string::npos ? std::string{} :
                payload.substr(0, first);
            const bool valid = first != std::string::npos && valid_goal_id(goal_id) &&
                (action_api
                    ? second == std::string::npos &&
                      parse_arguments(payload.substr(first + 1), opening, duration)
                    : second != std::string::npos &&
                      payload.substr(first + 1, second - first - 1) == "set-opening" &&
                      parse_arguments(payload.substr(second + 1), opening, duration)) &&
                std::memchr(request.payload, '\0', request.payload_size) == nullptr;
            if (!authorized) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::unauthorized);
            } else if (!valid) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::invalid_message);
            } else if (goal_state == 1) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::service_unavailable);
            } else {
                if (worker.joinable()) worker.join();
                active_goal = goal_id;
                goal_state = 1;
                const auto id = static_cast<std::uint64_t>(getpid()) << 32 | request.request_id;
                worker = std::thread([&, opening, duration, id] {
                    goal_state = execute_gripper(stopping, opening, duration, id) ? 2 : 3;
                });
                const std::string accepted = "running " + active_goal;
                response.payload_size = accepted.size();
                std::memcpy(response.payload, accepted.data(), accepted.size());
            }
        } else if (request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::skill_query_goal) ||
                   request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::action_query)) {
            struct _client_info client{};
            const std::string requested(request.payload, request.payload_size);
            if (ConnectClientInfo(info.scoid, &client, 0) != 0 ||
                client.nd != ND_LOCAL_NODE || client.cred.euid != manager_uid) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::unauthorized);
            } else if (requested != active_goal || !valid_goal_id(requested) ||
                       std::memchr(request.payload, '\0', request.payload_size) != nullptr) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::invalid_message);
            } else {
                const int state = goal_state.load();
                const char* label = state == 0 ? "idle" : state == 1 ? "running" :
                                    state == 2 ? "completed" : "failed";
                const std::string status = requested + " " + label;
                response.payload_size = status.size();
                std::memcpy(response.payload, status.data(), status.size());
            }
        } else {
            response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::unsupported_operation);
        }
        if (MsgReply(rcvid, EOK, &response, sizeof(response)) == -1)
            std::cerr << "gripper-set: MsgReply failed\n";
    }
    stopping = true;
    if (worker.joinable()) worker.join();
    name_detach(attachment, 0);
    return EXIT_SUCCESS;
}
