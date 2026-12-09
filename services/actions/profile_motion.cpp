#include "asteroid/hardware/qnx_payloads.hpp"
#include "asteroid/ipc/protocol.hpp"
#include "asteroid/ipc/qnx_client.hpp"
#include "asteroid/json.hpp"
#include "asteroid/safety/qnx_payloads.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

namespace {

union ReceiveBuffer { asteroid::ipc::Request request; _pulse pulse; };

bool valid_token(const std::string& value, std::size_t maximum) {
    return !value.empty() && value.size() <= maximum &&
        ((value.front() >= 'a' && value.front() <= 'z') ||
         (value.front() >= '0' && value.front() <= '9')) &&
        std::all_of(value.begin(), value.end(), [](char character) {
            return (character >= 'a' && character <= 'z') ||
                   (character >= '0' && character <= '9') ||
                   character == '.' || character == '_' || character == '-';
        });
}

bool read_profile(const char* path, asteroid::json::RobotProfileContract& profile) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        std::cerr << "profile-motion: could not open robot profile\n";
        return false;
    }
    input.seekg(0, std::ios::end);
    const std::streamoff size = input.tellg();
    if (size <= 0 || size > 1024 * 1024) {
        std::cerr << "profile-motion: robot profile must be between 1 byte and 1 MiB\n";
        return false;
    }
    input.seekg(0, std::ios::beg);
    std::string contents(static_cast<std::size_t>(size), '\0');
    if (!input.read(contents.data(), static_cast<std::streamsize>(size))) {
        std::cerr << "profile-motion: could not read robot profile\n";
        return false;
    }
    std::string error;
    if (!asteroid::json::read_robot_profile(contents, profile, error)) {
        std::cerr << "profile-motion: " << error << '\n';
        return false;
    }
    if (!profile.motion_actions.empty() &&
        profile.adapter_id != "mujoco.tcp" &&
        profile.adapter_id != "asteroid.virtual.reference") {
        std::cerr << "profile-motion: configured gestures require a supported simulation profile\n";
        return false;
    }
    return true;
}

bool copy_name(const char* source, std::size_t capacity, std::string& value) {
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
    if (!asteroid::ipc::send_request(asteroid::ipc::Operation::read_joint_state, {},
                                     response, asteroid::ipc::kHardwareServiceName) ||
        response.payload_size != sizeof(state)) return false;
    std::memcpy(&state, response.payload, sizeof(state));
    return state.interface_version == 1 && state.count > 0 &&
           state.count <= asteroid::hardware::qnx::kMaximumJoints;
}

bool send_pose(const asteroid::hardware::qnx::JointStatePayload& initial,
               const asteroid::json::RobotProfileContract::MotionAction& action,
               double multiplier, std::uint64_t request_id) {
    asteroid::safety::qnx::MotionRequestPayload request{};
    request.interface_version = 1;
    request.joint_count = initial.count;
    request.request_id = request_id;
    request.created_time_monotonic_ns = monotonic_now_ns();
    request.trajectory_duration_ns =
        static_cast<std::uint64_t>(action.duration_ms) * 1'000'000ULL;
    if (request.created_time_monotonic_ns == 0 ||
        request.joint_count > asteroid::safety::qnx::kMaximumJoints) return false;

    for (std::uint32_t index = 0; index < initial.count; ++index) {
        const auto& current = initial.joints[index];
        auto& target = request.joints[index];
        std::memcpy(target.name, current.name, sizeof(target.name));
        target.target_position_rad = current.position_rad;
        target.target_velocity_rad_per_sec = 0.0;
        std::string name;
        if (!copy_name(current.name, sizeof(current.name), name) ||
            !std::isfinite(current.position_rad)) return false;
        for (const auto& offset : action.joint_offsets) {
            if (name == offset.joint_name) {
                target.target_position_rad += multiplier * offset.offset_rad;
            }
        }
        if (!std::isfinite(target.target_position_rad)) return false;
    }

    const std::string_view wire(reinterpret_cast<const char*>(&request), sizeof(request));
    asteroid::ipc::Response response{};
    if (!asteroid::ipc::send_request(asteroid::ipc::Operation::validate_motion, wire,
                                     response, asteroid::ipc::kSafetyServiceName) ||
        response.payload_size != sizeof(asteroid::safety::qnx::ValidationResultPayload)) {
        std::cerr << "profile-motion: Safety service did not return a validation result\n";
        return false;
    }
    asteroid::safety::qnx::ValidationResultPayload result{};
    std::memcpy(&result, response.payload, sizeof(result));
    if (result.rejection_code != 0) {
        std::cerr << "profile-motion: Safety rejected motion: " << result.detail << '\n';
        return false;
    }
    return true;
}

bool wait_until_settled(const std::atomic<bool>& stopping,
                        asteroid::hardware::qnx::JointStatePayload& state) {
    constexpr double kSettledVelocityRadPerSecond = 0.10;
    constexpr unsigned kRequiredQuietSamples = 5;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    unsigned quiet_samples = 0;
    while (!stopping.load() && std::chrono::steady_clock::now() < deadline) {
        asteroid::hardware::qnx::JointStatePayload current{};
        if (!read_joint_state(current) || current.count != state.count) {
            std::cerr << "profile-motion: joint feedback unavailable before motion\n";
            return false;
        }
        bool settled = true;
        for (std::uint32_t index = 0; index < current.count; ++index) {
            const double velocity = current.joints[index].velocity_rad_per_sec;
            if (!std::isfinite(velocity) ||
                std::abs(velocity) > kSettledVelocityRadPerSecond) {
                settled = false;
                break;
            }
        }
        quiet_samples = settled ? quiet_samples + 1 : 0;
        state = current;
        if (quiet_samples >= kRequiredQuietSamples) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (!stopping.load())
        std::cerr << "profile-motion: joints did not settle before the gesture\n";
    return false;
}

bool wait_for_pose(const std::atomic<bool>& stopping,
                   const asteroid::hardware::qnx::JointStatePayload& initial,
                   const asteroid::json::RobotProfileContract::MotionAction& action,
                   double multiplier) {
    constexpr double kPositionToleranceRad = 0.05;
    constexpr double kSettledVelocityRadPerSecond = 0.10;
    constexpr unsigned kRequiredQuietSamples = 5;
    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::milliseconds(action.duration_ms + 10000);
    unsigned quiet_samples = 0;
    while (!stopping.load() && std::chrono::steady_clock::now() < deadline) {
        asteroid::hardware::qnx::JointStatePayload state{};
        if (!read_joint_state(state)) {
            std::cerr << "profile-motion: joint feedback is unavailable\n";
            return false;
        }
        if (state.count != initial.count) {
            std::cerr << "profile-motion: joint feedback schema changed during the action\n";
            return false;
        }
        bool reached = true;
        for (const auto& offset : action.joint_offsets) {
            bool found_initial = false;
            bool found_feedback = false;
            double starting_position = 0.0;
            double current_position = 0.0;
            double current_velocity = 0.0;
            for (std::uint32_t index = 0; index < initial.count; ++index) {
                std::string name;
                if (!copy_name(initial.joints[index].name,
                               sizeof(initial.joints[index].name), name)) return false;
                if (name == offset.joint_name) {
                    starting_position = initial.joints[index].position_rad;
                    found_initial = true;
                }
            }
            for (std::uint32_t index = 0; index < state.count; ++index) {
                std::string name;
                if (!copy_name(state.joints[index].name,
                               sizeof(state.joints[index].name), name)) return false;
                if (name == offset.joint_name) {
                    current_position = state.joints[index].position_rad;
                    current_velocity = state.joints[index].velocity_rad_per_sec;
                    found_feedback = true;
                    break;
                }
            }
            if (!found_initial || !found_feedback) {
                std::cerr << "profile-motion: a configured joint is missing from feedback\n";
                return false;
            }
            const double target = starting_position + multiplier * offset.offset_rad;
            reached &= std::isfinite(current_position) && std::isfinite(current_velocity) &&
                std::abs(current_position - target) <= kPositionToleranceRad &&
                std::abs(current_velocity) <= kSettledVelocityRadPerSecond;
        }
        quiet_samples = reached ? quiet_samples + 1 : 0;
        if (quiet_samples >= kRequiredQuietSamples) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (!stopping.load())
        std::cerr << "profile-motion: motion target was not reached within tolerance\n";
    return false;
}

bool perform_action(const std::atomic<bool>& stopping,
                    const asteroid::json::RobotProfileContract::MotionAction& action,
                    std::uint64_t sequence) {
    asteroid::hardware::qnx::JointStatePayload initial{};
    if (!read_joint_state(initial)) {
        std::cerr << "profile-motion: joint feedback is unavailable\n";
        return false;
    }
    if (!wait_until_settled(stopping, initial)) return false;
    const std::uint64_t base_id = static_cast<std::uint64_t>(getpid()) << 32;
    const std::uint64_t move_id = base_id | (sequence * 2 + 1);
    const std::uint64_t return_id = base_id | (sequence * 2 + 2);
    if (!send_pose(initial, action, 1.0, move_id)) return false;
    if (!wait_for_pose(stopping, initial, action, 1.0)) return false;
    if (stopping.load()) return false;
    if (!send_pose(initial, action, 0.0, return_id)) {
        std::cerr << "profile-motion: Safety rejected the return-to-start pose\n";
        return false;
    }
    return wait_for_pose(stopping, initial, action, 0.0);
}

const asteroid::json::RobotProfileContract::MotionAction* find_action(
    const asteroid::json::RobotProfileContract& profile, const std::string& id) {
    const auto found = std::find_if(profile.motion_actions.begin(),
                                    profile.motion_actions.end(),
        [&id](const auto& action) { return action.id == id; });
    return found == profile.motion_actions.end() ? nullptr : &*found;
}

}  // namespace

int main(int argc, char** argv) {
    char* end = nullptr;
    const unsigned long manager_uid_value =
        argc == 4 ? std::strtoul(argv[2], &end, 10) : 0;
    if (argc != 4 || argv[1][0] == '\0' || end == argv[2] || *end != '\0' ||
        manager_uid_value > static_cast<unsigned long>(std::numeric_limits<uid_t>::max())) {
        std::cerr << "profile-motion: expected service name, trusted manager UID, and profile\n";
        return EXIT_FAILURE;
    }
    asteroid::json::RobotProfileContract profile{};
    if (!read_profile(argv[3], profile)) return EXIT_FAILURE;
    const uid_t manager_uid = static_cast<uid_t>(manager_uid_value);
    name_attach_t* attachment = name_attach(nullptr, argv[1], 0);
    if (attachment == nullptr) {
        std::cerr << "profile-motion: name_attach failed\n";
        return EXIT_FAILURE;
    }

    std::atomic<bool> stopping{false};
    std::atomic<int> goal_state{0};
    std::atomic<std::uint64_t> sequence{0};
    std::string active_goal_id;
    std::string active_action_id;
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
        } else if (request.operation == static_cast<std::uint32_t>(
                       asteroid::ipc::Operation::action_execute_json)) {
            struct _client_info client{};
            const std::string payload(request.payload, request.payload_size);
            const std::size_t first = payload.find('|');
            const std::size_t second = first == std::string::npos
                ? std::string::npos : payload.find('|', first + 1);
            const std::string goal_id = first == std::string::npos
                ? std::string{} : payload.substr(0, first);
            const std::string action_id = second == std::string::npos
                ? std::string{} : payload.substr(first + 1, second - first - 1);
            const std::string arguments = second == std::string::npos
                ? std::string{} : payload.substr(second + 1);
            const auto* action = find_action(profile, action_id);
            const bool authorized = ConnectClientInfo(info.scoid, &client, 0) == 0 &&
                                    client.nd == ND_LOCAL_NODE && client.cred.euid == manager_uid;
            if (!authorized) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::unauthorized);
            } else if (!valid_token(goal_id, 48) || action == nullptr ||
                       arguments != "{}" ||
                       std::memchr(request.payload, '\0', request.payload_size) != nullptr) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::invalid_message);
            } else if (goal_state.load() == 1 || goal_id == active_goal_id) {
                response.status = static_cast<std::uint32_t>(
                    asteroid::ipc::Status::service_unavailable);
            } else {
                if (ability.joinable()) ability.join();
                active_goal_id = goal_id;
                active_action_id = action_id;
                goal_state.store(1);
                const std::uint64_t action_sequence = sequence.fetch_add(1) + 1;
                ability = std::thread([&, action, action_sequence] {
                    goal_state.store(perform_action(stopping, *action, action_sequence) ? 2 : 3);
                });
                const std::string accepted = "running " + active_goal_id;
                response.payload_size = static_cast<std::uint32_t>(accepted.size());
                std::memcpy(response.payload, accepted.data(), accepted.size());
            }
        } else if (request.operation == static_cast<std::uint32_t>(
                       asteroid::ipc::Operation::action_query)) {
            struct _client_info client{};
            const std::string payload(request.payload, request.payload_size);
            const std::size_t separator = payload.find('|');
            const std::string requested = separator == std::string::npos
                ? std::string{} : payload.substr(0, separator);
            const std::string requested_action = separator == std::string::npos
                ? std::string{} : payload.substr(separator + 1);
            if (ConnectClientInfo(info.scoid, &client, 0) != 0 ||
                client.nd != ND_LOCAL_NODE || client.cred.euid != manager_uid) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::unauthorized);
            } else if (!valid_token(requested, 48) ||
                       find_action(profile, requested_action) == nullptr ||
                       requested != active_goal_id || requested_action != active_action_id ||
                       std::memchr(request.payload, '\0', request.payload_size) != nullptr) {
                response.status = static_cast<std::uint32_t>(
                    asteroid::ipc::Status::invalid_message);
            } else {
                const int state = goal_state.load();
                const char* label = state == 0 ? "idle" : state == 1 ? "running" :
                                    state == 2 ? "completed" : "failed";
                const std::string status = requested + " " + label;
                response.payload_size = static_cast<std::uint32_t>(status.size());
                std::memcpy(response.payload, status.data(), status.size());
            }
        } else {
            response.status = static_cast<std::uint32_t>(
                asteroid::ipc::Status::unsupported_operation);
        }
        if (MsgReply(rcvid, EOK, &response, sizeof(response)) == -1)
            std::cerr << "profile-motion: MsgReply failed\n";
    }
    if (ability.joinable()) ability.join();
    name_detach(attachment, 0);
    return EXIT_SUCCESS;
}
