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
#include <functional>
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

bool copy_string(const char* source, std::size_t capacity, std::string& value) {
    const void* terminator = std::memchr(source, '\0', capacity);
    if (terminator == nullptr || terminator == source) return false;
    value.assign(source, static_cast<const char*>(terminator) - source);
    return true;
}

std::uint64_t monotonic_now_ns() {
    timespec now{};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
    return static_cast<std::uint64_t>(now.tv_sec) * 1'000'000'000ULL +
           static_cast<std::uint64_t>(now.tv_nsec);
}

bool read_joint_state(asteroid::hardware::qnx::JointStatePayload& state) {
    asteroid::ipc::Response response{};
    if (!asteroid::ipc::send_request(asteroid::ipc::Operation::read_joint_state, {}, response,
                                     asteroid::ipc::kHardwareServiceName) ||
        response.payload_size != sizeof(state)) return false;
    std::memcpy(&state, response.payload, sizeof(state));
    return state.interface_version == 1 && state.count > 0 &&
           state.count <= asteroid::hardware::qnx::kMaximumJoints;
}

bool send_pose(const asteroid::hardware::qnx::JointStatePayload& state,
               double shoulder_pitch, double elbow, std::uint64_t request_id) {
    asteroid::safety::qnx::MotionRequestPayload request{};
    request.interface_version = 1;
    request.joint_count = state.count;
    request.request_id = request_id;
    request.created_time_monotonic_ns = monotonic_now_ns();
    request.trajectory_duration_ns = 5'000'000'000ULL;
    if (request.created_time_monotonic_ns == 0 ||
        request.joint_count > asteroid::safety::qnx::kMaximumJoints) return false;

    bool found_shoulder = false;
    bool found_elbow = false;
    for (std::uint32_t index = 0; index < state.count; ++index) {
        const auto& current = state.joints[index];
        auto& target = request.joints[index];
        std::memcpy(target.name, current.name, sizeof(target.name));
        target.target_position_rad = current.position_rad;
        target.target_velocity_rad_per_sec = 0.0;
        std::string name;
        if (!copy_string(current.name, sizeof(current.name), name)) return false;
        if (name == "left_shoulder_pitch") {
            target.target_position_rad = shoulder_pitch;
            found_shoulder = true;
        } else if (name == "left_elbow") {
            target.target_position_rad = elbow;
            found_elbow = true;
        }
    }
    if (!found_shoulder || !found_elbow) return false;

    const std::string_view wire(reinterpret_cast<const char*>(&request), sizeof(request));
    asteroid::ipc::Response response{};
    if (!asteroid::ipc::send_request(asteroid::ipc::Operation::validate_motion, wire, response,
                                     asteroid::ipc::kSafetyServiceName) ||
        response.payload_size != sizeof(asteroid::safety::qnx::ValidationResultPayload)) {
        return false;
    }
    asteroid::safety::qnx::ValidationResultPayload result{};
    std::memcpy(&result, response.payload, sizeof(result));
    if (result.rejection_code != 0) {
        std::cerr << "humanoid-wave: Safety rejected motion: " << result.detail << '\n';
        return false;
    }
    return true;
}

bool wait_until_settled(const std::atomic<bool>& stopping, const char* phase) {
    constexpr double kSettledVelocityRadPerSecond = 0.10;
    constexpr unsigned kRequiredQuietSamples = 5;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    unsigned quiet_samples = 0;
    while (!stopping.load() && std::chrono::steady_clock::now() < deadline) {
        asteroid::hardware::qnx::JointStatePayload state{};
        if (!read_joint_state(state)) {
            std::cerr << "humanoid-wave: joint feedback unavailable while waiting for "
                      << phase << '\n';
            return false;
        }
        bool settled = true;
        for (std::uint32_t index = 0; index < state.count; ++index) {
            if (!std::isfinite(state.joints[index].velocity_rad_per_sec) ||
                std::abs(state.joints[index].velocity_rad_per_sec) >
                    kSettledVelocityRadPerSecond) {
                settled = false;
                break;
            }
        }
        quiet_samples = settled ? quiet_samples + 1 : 0;
        if (quiet_samples >= kRequiredQuietSamples) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (stopping.load()) return false;
    std::cerr << "humanoid-wave: joints did not settle before " << phase << '\n';
    return false;
}

bool wait_for_pose(const std::atomic<bool>& stopping, double shoulder_target,
                   double elbow_target, const char* phase) {
    constexpr double kPositionToleranceRad = 0.05;
    constexpr double kSettledVelocityRadPerSecond = 0.10;
    constexpr unsigned kRequiredQuietSamples = 5;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    unsigned quiet_samples = 0;
    while (!stopping.load() && std::chrono::steady_clock::now() < deadline) {
        asteroid::hardware::qnx::JointStatePayload state{};
        if (!read_joint_state(state)) {
            std::cerr << "humanoid-wave: joint feedback unavailable while checking "
                      << phase << '\n';
            return false;
        }
        bool found_shoulder = false;
        bool found_elbow = false;
        bool reached = true;
        for (std::uint32_t index = 0; index < state.count; ++index) {
            std::string name;
            if (!copy_string(state.joints[index].name,
                             sizeof(state.joints[index].name), name)) {
                std::cerr << "humanoid-wave: malformed joint name while checking "
                          << phase << '\n';
                return false;
            }
            const auto& joint = state.joints[index];
            if (name == "left_shoulder_pitch") {
                found_shoulder = true;
                reached &= std::abs(joint.position_rad - shoulder_target) <=
                           kPositionToleranceRad;
                reached &= std::abs(joint.velocity_rad_per_sec) <=
                           kSettledVelocityRadPerSecond;
            } else if (name == "left_elbow") {
                found_elbow = true;
                reached &= std::abs(joint.position_rad - elbow_target) <=
                           kPositionToleranceRad;
                reached &= std::abs(joint.velocity_rad_per_sec) <=
                           kSettledVelocityRadPerSecond;
            }
        }
        if (!found_shoulder || !found_elbow) {
            std::cerr << "humanoid-wave: commanded joints are missing while checking "
                      << phase << '\n';
            return false;
        }
        quiet_samples = reached ? quiet_samples + 1 : 0;
        if (quiet_samples >= kRequiredQuietSamples) {
            std::cerr << "humanoid-wave: " << phase
                      << " target reached within position tolerance\n";
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (stopping.load()) return false;
    std::cerr << "humanoid-wave: " << phase
              << " target was not reached within position tolerance\n";
    return false;
}

bool wait_for_trajectory(const std::atomic<bool>& stopping) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!stopping.load() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return !stopping.load();
}

bool perform_wave_once(const std::atomic<bool>& stopping, std::uint32_t cycle) {
    if (!wait_until_settled(stopping, "the initial reference pose")) return false;
    asteroid::hardware::qnx::JointStatePayload initial{};
    if (!read_joint_state(initial)) {
        std::cerr << "humanoid-wave: joint feedback is unavailable\n";
        return false;
    }
    double starting_shoulder = 0.0;
    double starting_elbow = 0.0;
    bool found_shoulder = false;
    bool found_elbow = false;
    for (std::uint32_t index = 0; index < initial.count; ++index) {
        std::string name;
        if (!copy_string(initial.joints[index].name, sizeof(initial.joints[index].name), name)) {
            std::cerr << "humanoid-wave: hardware returned a malformed joint name\n";
            return false;
        }
        if (name == "left_shoulder_pitch") {
            starting_shoulder = initial.joints[index].position_rad;
            found_shoulder = true;
        } else if (name == "left_elbow") {
            starting_elbow = initial.joints[index].position_rad;
            found_elbow = true;
        }
    }
    if (!found_shoulder || !found_elbow) {
        std::cerr << "humanoid-wave: H1 arm joints are missing\n";
        return false;
    }

    const std::uint64_t base_id = static_cast<std::uint64_t>(getpid()) << 32;
    // Keep this gesture slow and local; the reference model has no balance controller.
    const std::uint64_t raise_request_id = base_id | (static_cast<std::uint64_t>(cycle) * 2 + 1);
    const std::uint64_t return_request_id = base_id | (static_cast<std::uint64_t>(cycle) * 2 + 2);
    if (!send_pose(initial, starting_shoulder + 0.12, starting_elbow + 0.12, raise_request_id)) {
        return false;
    }
    std::cerr << "humanoid-wave: arm raise accepted by Safety\n";
    if (!wait_for_trajectory(stopping) ||
        !wait_for_pose(stopping, starting_shoulder + 0.12, starting_elbow + 0.12,
                       "the raised pose")) return false;

    asteroid::hardware::qnx::JointStatePayload current{};
    if (!read_joint_state(current) ||
        !send_pose(current, starting_shoulder, starting_elbow, return_request_id)) {
        std::cerr << "humanoid-wave: return pose was not accepted\n";
        return false;
    }
    std::cerr << "humanoid-wave: return pose accepted by Safety\n";
    return wait_for_trajectory(stopping) &&
           wait_for_pose(stopping, starting_shoulder, starting_elbow, "the return pose");
}

bool perform_wave(const std::atomic<bool>& stopping, std::uint32_t repetitions) {
    for (std::uint32_t cycle = 0; cycle < repetitions && !stopping.load(); ++cycle) {
        if (!perform_wave_once(stopping, cycle)) return false;
    }
    return !stopping.load();
}

bool parse_wave_arguments(const std::string& json, std::uint32_t& repetitions) {
    std::size_t position = 0;
    const auto skip_space = [&] {
        while (position < json.size() && (json[position] == ' ' || json[position] == '\t' ||
               json[position] == '\r' || json[position] == '\n')) ++position;
    };
    const auto consume = [&](const char* text) {
        const std::size_t length = std::strlen(text);
        if (json.compare(position, length, text) != 0) return false;
        position += length;
        return true;
    };
    skip_space();
    if (!consume("{")) return false;
    skip_space();
    if (!consume("\"repetitions\"")) return false;
    skip_space();
    if (!consume(":")) return false;
    skip_space();
    const std::size_t number_start = position;
    while (position < json.size() && json[position] >= '0' && json[position] <= '9') ++position;
    if (position == number_start) return false;
    char* end = nullptr;
    const std::string number = json.substr(number_start, position - number_start);
    const unsigned long parsed = std::strtoul(number.c_str(), &end, 10);
    if (end == number.c_str() || *end != '\0' || parsed < 1 || parsed > 3) return false;
    skip_space();
    if (!consume("}")) return false;
    skip_space();
    if (position != json.size()) return false;
    repetitions = static_cast<std::uint32_t>(parsed);
    return true;
}

}  // namespace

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
        std::cerr << "humanoid-wave: expected service name and trusted manager UID\n";
        return EXIT_FAILURE;
    }
#if defined(ASTEROID_BUILTIN_ACTION_SERVICE)
    if (!reference_profile_is_simulation(argv[3])) {
        std::cerr << "humanoid-wave: built-in action is restricted to the H1 MuJoCo profile\n";
        return EXIT_FAILURE;
    }
#endif
    const uid_t manager_uid = static_cast<uid_t>(manager_uid_value);
    name_attach_t* attachment = name_attach(nullptr, argv[1], 0);
    if (attachment == nullptr) {
        std::cerr << "humanoid-wave: name_attach failed\n";
        return EXIT_FAILURE;
    }

    std::atomic<bool> stopping{false};
    std::atomic<int> goal_state{0};
    std::string active_goal_id;
    std::thread ability;
    bool running = true;
    while (running) {
        ReceiveBuffer received{};
        _msg_info info{};
        const rcvid_t rcvid = MsgReceive(attachment->chid, &received, sizeof(received), &info);
        if (rcvid == -1) {
            if (errno == EINTR) continue;
            stopping.store(true);
            if (ability.joinable()) ability.join();
            name_detach(attachment, 0);
            return EXIT_FAILURE;
        }
        if (rcvid == 0) {
            if (received.pulse.code == _PULSE_CODE_DISCONNECT) ConnectDetach(received.pulse.scoid);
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
            if (ConnectClientInfo(info.scoid, &client, 0) != 0 ||
                client.nd != ND_LOCAL_NODE || client.cred.euid != manager_uid) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::unauthorized);
            } else {
                constexpr char stopping_message[] = "stopping";
                response.payload_size = sizeof(stopping_message) - 1;
                std::memcpy(response.payload, stopping_message, sizeof(stopping_message) - 1);
                stopping.store(true);
                running = false;
            }
        } else if (request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::skill_execute_goal) ||
                   request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::skill_execute_goal_json) ||
                   request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::action_execute_json)) {
            struct _client_info client{};
            const std::string payload(request.payload, request.payload_size);
            const bool action_api = request.operation == static_cast<std::uint32_t>(
                asteroid::ipc::Operation::action_execute_json);
            const bool json_goal = action_api || request.operation == static_cast<std::uint32_t>(
                asteroid::ipc::Operation::skill_execute_goal_json);
            const auto first_separator = payload.find('|');
            const auto second_separator = first_separator == std::string::npos ? first_separator :
                payload.find('|', first_separator + 1);
            const std::string goal_id = first_separator == std::string::npos ? std::string{} :
                payload.substr(0, first_separator);
            std::uint32_t repetitions = 1;
            const bool valid_goal = action_api
                ? valid_goal_id(goal_id) && second_separator == std::string::npos &&
                  parse_wave_arguments(payload.substr(first_separator + 1), repetitions)
                : json_goal
                    ? valid_goal_id(goal_id) && second_separator != std::string::npos &&
                      payload.substr(first_separator + 1, second_separator - first_separator - 1) == "wave" &&
                      parse_wave_arguments(payload.substr(second_separator + 1), repetitions)
                    : valid_goal_id(goal_id) && payload.substr(first_separator + 1) == "wave";
            const bool authorized = ConnectClientInfo(info.scoid, &client, 0) == 0 &&
                                    client.nd == ND_LOCAL_NODE && client.cred.euid == manager_uid;
            if (!authorized) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::unauthorized);
            } else if (!valid_goal ||
                       std::memchr(request.payload, '\0', request.payload_size) != nullptr) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::invalid_message);
            } else if (goal_state.load() == 1 || goal_id == active_goal_id) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::service_unavailable);
            } else {
                if (ability.joinable()) ability.join();
                active_goal_id = goal_id;
                goal_state.store(1);
                ability = std::thread([&, repetitions] {
                    goal_state.store(perform_wave(stopping, repetitions) ? 2 : 3);
                });
                const std::string accepted = "running " + active_goal_id;
                response.payload_size = static_cast<std::uint32_t>(accepted.size());
                std::memcpy(response.payload, accepted.data(), accepted.size());
            }
        } else if (request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::skill_query_goal) ||
                   request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::action_query)) {
            struct _client_info client{};
            const std::string requested(request.payload, request.payload_size);
            if (ConnectClientInfo(info.scoid, &client, 0) != 0 ||
                client.nd != ND_LOCAL_NODE || client.cred.euid != manager_uid) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::unauthorized);
            } else if (!valid_goal_id(requested) || requested != active_goal_id ||
                       std::memchr(request.payload, '\0', request.payload_size) != nullptr) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::invalid_message);
            } else {
                const int state = goal_state.load();
                const char* label = state == 0 ? "idle" : state == 1 ? "running" :
                                    state == 2 ? "completed" : "failed";
                const std::string status = requested + " " + label;
                response.payload_size = static_cast<std::uint32_t>(status.size());
                std::memcpy(response.payload, status.data(), status.size());
            }
        } else {
            response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::unsupported_operation);
        }
        if (MsgReply(rcvid, EOK, &response, sizeof(response)) == -1) {
            std::cerr << "humanoid-wave: MsgReply failed\n";
        }
    }
    if (ability.joinable()) ability.join();
    name_detach(attachment, 0);
    return EXIT_SUCCESS;
}
