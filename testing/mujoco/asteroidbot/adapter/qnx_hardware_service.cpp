#include "mujoco_tcp_adapter.hpp"
#include "asteroid/hardware/qnx_payloads.hpp"
#include "asteroid/json.hpp"
#include "asteroid/ipc/protocol.hpp"
#include "asteroid/log.hpp"
#include "asteroid/security/identity_policy.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <unistd.h>
#include <vector>

namespace {

using asteroid::hardware::HardwareErrorCode;
using asteroid::hardware::JointState;
using asteroid::ipc::Request;
using asteroid::ipc::Response;
using asteroid::ipc::Status;

union ReceiveBuffer {
    Request request;
    _pulse pulse;
};

Response make_response(const Request& request, Status status) {
    Response response{};
    response.protocol_version = asteroid::ipc::kProtocolVersion;
    response.status = static_cast<std::uint32_t>(status);
    response.request_id = request.request_id;
    response.service_pid = static_cast<std::uint32_t>(getpid());
    return response;
}

bool copy_wire_name(char (&destination)[asteroid::hardware::qnx::kIdentifierBytes],
                    const std::string& source) {
    if (source.empty() || source.size() >= sizeof(destination)) {
        return false;
    }
    std::memcpy(destination, source.data(), source.size());
    return true;
}

void set_failure(Response& response, Status status, const char* detail) {
    response.status = static_cast<std::uint32_t>(status);
    const std::size_t length = std::min<std::size_t>(std::strlen(detail), asteroid::ipc::kPayloadCapacity);
    response.payload_size = static_cast<std::uint32_t>(length);
    std::memcpy(response.payload, detail, length);
}

using AdapterPtr = std::unique_ptr<asteroid::hardware::HardwareAdapter>;

AdapterPtr connect_adapter(const std::string& adapter_id, const std::string& host,
                           std::uint16_t port,
                           asteroid::hardware::HardwareError& error) {
    if (adapter_id == "mujoco.tcp") {
        return asteroid::hardware::MujocoTcpAdapter::connect(host, port, error);
    }
    error = {HardwareErrorCode::unsupported_capability,
             "unsupported hardware adapter id: " + adapter_id};
    return nullptr;
}

AdapterPtr connect_profile_adapter(const asteroid::json::RobotProfileContract& profile,
                                   const std::string& host, std::uint16_t port,
                                   asteroid::hardware::HardwareError& error) {
    AdapterPtr adapter = connect_adapter(profile.adapter_id, host, port, error);
    if (!adapter) return nullptr;
    const auto& actual = adapter->capabilities().provided;
    if (actual.size() != profile.capabilities.size()) {
        error = {HardwareErrorCode::hardware_fault,
                 "adapter capability count does not match robot profile"};
        return nullptr;
    }
    for (const auto& declared : profile.capabilities) {
        const bool available = adapter->capabilities().supports(
            {declared.id, declared.interface_version});
        if (!available) {
            error = {HardwareErrorCode::hardware_fault,
                     "adapter does not match profile capability " + declared.id + "@" +
                         std::to_string(declared.interface_version)};
            return nullptr;
        }
    }
    return adapter;
}

void mark_adapter_failure(AdapterPtr& adapter,
                          const asteroid::hardware::HardwareError& error,
                          std::chrono::steady_clock::time_point& next_reconnect) {
    if (error.code == HardwareErrorCode::unavailable) {
        adapter.reset();
        next_reconnect = std::chrono::steady_clock::now();
    }
}

bool parse_arguments(int argc, char** argv, std::string& profile_path,
                     std::string& host, std::uint16_t& port,
                     std::string& identity_policy_path) {
    if (argc != 9 || std::strcmp(argv[1], "--profile") != 0 ||
        std::strcmp(argv[3], "--host") != 0 ||
        std::strcmp(argv[5], "--port") != 0 ||
        std::strcmp(argv[7], "--identity-policy") != 0) {
        return false;
    }
    profile_path = argv[2];
    host = argv[4];
    char* end = nullptr;
    const long parsed = std::strtol(argv[6], &end, 10);
    if (profile_path.empty() || end == argv[6] || *end != '\0' || parsed < 1 || parsed > 65535) {
        return false;
    }
    port = static_cast<std::uint16_t>(parsed);
    identity_policy_path = argv[8];
    return !host.empty();
}

bool load_profile(const std::string& profile_path,
                  asteroid::json::RobotProfileContract& contract,
                          std::string& error) {
    std::ifstream profile(profile_path, std::ios::binary);
    if (!profile) {
        error = "could not open robot profile";
        return false;
    }
    profile.seekg(0, std::ios::end);
    const std::streamoff size = profile.tellg();
    if (size <= 0 || size > 1024 * 1024) {
        error = "robot profile must be between 1 byte and 1 MiB";
        return false;
    }
    profile.seekg(0, std::ios::beg);
    std::string contents(static_cast<std::size_t>(size), '\0');
    if (!profile.read(&contents[0], size)) {
        error = "could not read robot profile";
        return false;
    }
    if (!asteroid::json::read_robot_profile(contents, contract, error))
        return false;
    if (contract.adapter_interface_version != 1) {
        error = "hardware adapter interface version is unsupported";
        return false;
    }
    if (contract.adapter_id != "mujoco.tcp") {
        error = "unsupported hardware adapter id: " + contract.adapter_id;
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    std::string host;
    std::string profile_path;
    std::uint16_t port = 0;
    std::string identity_policy_path;
    if (!parse_arguments(argc, argv, profile_path, host, port, identity_policy_path)) {
        asteroid::log(asteroid::LogLevel::error, "hardware-service",
                      "usage: asteroid_hardware_service --profile <robot-profile.json> --host <bridge-host> --port <bridge-port> --identity-policy <path>");
        return EXIT_FAILURE;
    }
    asteroid::json::RobotProfileContract robot_profile{};
    std::string profile_error;
    if (!load_profile(profile_path, robot_profile, profile_error)) {
        asteroid::log(asteroid::LogLevel::error, "hardware-service", profile_error);
        return EXIT_FAILURE;
    }
    asteroid::security::IdentityPolicy identity_policy{};
    std::string policy_error;
    if (!identity_policy.load(identity_policy_path, policy_error)) {
        asteroid::log(asteroid::LogLevel::error, "hardware-service", policy_error);
        return EXIT_FAILURE;
    }
    const auto* service_principal = identity_policy.find_uid(geteuid());
    if (service_principal == nullptr || service_principal->name != "asteroid.hardware") {
        asteroid::log(asteroid::LogLevel::error, "hardware-service",
                      "hardware service must run as the asteroid.hardware identity");
        return EXIT_FAILURE;
    }

    asteroid::hardware::HardwareError error{};
    AdapterPtr adapter = connect_profile_adapter(robot_profile, host, port, error);
    if (!adapter) {
        if (error.code != HardwareErrorCode::unavailable) {
            asteroid::log(asteroid::LogLevel::error, "hardware-service", error.detail);
            return EXIT_FAILURE;
        }
        asteroid::log(asteroid::LogLevel::warning, "hardware-service",
                      "starting without simulator adapter: " + error.detail);
    }

    name_attach_t* attachment = name_attach(nullptr, asteroid::ipc::kHardwareServiceName, 0);
    if (attachment == nullptr) {
        asteroid::log(asteroid::LogLevel::error, "hardware-service", "name_attach failed");
        return EXIT_FAILURE;
    }

    asteroid::log(asteroid::LogLevel::info, "hardware-service", "registered asteroid-hardware");
    auto retry_delay = std::chrono::milliseconds(500);
    const auto maximum_retry_delay = std::chrono::seconds(5);
    auto next_reconnect = adapter ? std::chrono::steady_clock::time_point::max()
                                  : std::chrono::steady_clock::now() + retry_delay;
    asteroid::hardware::CameraFrame cached_camera_frame{};
    std::uint32_t cached_camera_frame_id = 0;
    std::uint32_t next_camera_frame_id = 1;
    auto camera_frame_expires = std::chrono::steady_clock::time_point::min();
    bool running = true;
    while (running) {
        if (!adapter && std::chrono::steady_clock::now() >= next_reconnect) {
            asteroid::hardware::HardwareError reconnect_error{};
            adapter = connect_profile_adapter(robot_profile, host, port, reconnect_error);
            if (adapter) {
                retry_delay = std::chrono::milliseconds(500);
                next_reconnect = std::chrono::steady_clock::time_point::max();
                asteroid::log(asteroid::LogLevel::info, "hardware-service",
                              "reconnected to MuJoCo hardware adapter");
            } else {
                if (reconnect_error.code != HardwareErrorCode::unavailable) {
                    asteroid::log(asteroid::LogLevel::error, "hardware-service",
                                  reconnect_error.detail);
                    name_detach(attachment, 0);
                    return EXIT_FAILURE;
                }
                asteroid::log(asteroid::LogLevel::warning, "hardware-service",
                              reconnect_error.detail);
                next_reconnect = std::chrono::steady_clock::now() + retry_delay;
                retry_delay = std::min(retry_delay * 2,
                    std::chrono::duration_cast<std::chrono::milliseconds>(maximum_retry_delay));
            }
        }
        ReceiveBuffer received{};
        _msg_info info{};
        const rcvid_t receive_id = MsgReceive(attachment->chid, &received, sizeof(received), &info);
        if (receive_id == -1) {
            if (errno == EINTR) {
                continue;
            }
            asteroid::log(asteroid::LogLevel::error, "hardware-service", "MsgReceive failed");
            name_detach(attachment, 0);
            return EXIT_FAILURE;
        }
        if (receive_id == 0) {
            if (received.pulse.code == _PULSE_CODE_DISCONNECT) {
                ConnectDetach(received.pulse.scoid);
            }
            continue;
        }

        const Request& request = received.request;
        Response response = make_response(request, Status::ok);
        if (info.msglen != sizeof(request) || request.payload_size > sizeof(request.payload)) {
            set_failure(response, Status::invalid_message, "request size or payload is invalid");
        } else if (request.protocol_version != asteroid::ipc::kProtocolVersion) {
            set_failure(response, Status::unsupported_version, "unsupported protocol version");
        } else if (!adapter && request.operation != static_cast<std::uint32_t>(
                       asteroid::ipc::Operation::shutdown) &&
                   request.operation != static_cast<std::uint32_t>(
                       asteroid::ipc::Operation::health)) {
            set_failure(response, Status::service_unavailable,
                        "simulator adapter is disconnected; reconnect is pending");
        } else if (request.operation == static_cast<std::uint32_t>(
                       asteroid::ipc::Operation::command_joint_targets)) {
            struct _client_info client{};
            const auto* caller = ConnectClientInfo(info.scoid, &client, 0) == 0 &&
                                 client.nd == ND_LOCAL_NODE
                ? identity_policy.find_uid(client.cred.euid) : nullptr;
            if (caller == nullptr || caller->name != "asteroid.safety" ||
                caller->permissions.count("hardware.command") == 0) {
                set_failure(response, Status::unauthorized, "caller is not the configured safety service UID");
            } else if (!adapter->capabilities().supports(
                           {asteroid::hardware::kMotionRequestCapability, 1})) {
                set_failure(response, Status::unsupported_operation,
                            "hardware adapter does not support motion requests");
            } else if (request.payload_size != sizeof(asteroid::hardware::qnx::JointCommandPayload)) {
                set_failure(response, Status::invalid_message, "joint command payload size is invalid");
            } else {
                asteroid::hardware::qnx::JointCommandPayload payload{};
                std::memcpy(&payload, request.payload, sizeof(payload));
                if (payload.interface_version != 1 || payload.count == 0 ||
                    payload.count > asteroid::hardware::qnx::kMaximumJoints ||
                    payload.trajectory_duration_ns == 0 ||
                    payload.trajectory_duration_ns > 60'000'000'000ULL) {
                    set_failure(response, Status::invalid_message, "joint command metadata is invalid");
                } else {
                    asteroid::hardware::JointCommand command{};
                    command.interface_version = payload.interface_version;
                    command.trajectory_duration_ns = payload.trajectory_duration_ns;
                    bool valid = true;
                    for (std::uint32_t index = 0; index < payload.count; ++index) {
                        const auto& record = payload.joints[index];
                        const void* terminator = std::memchr(record.name, '\0', sizeof(record.name));
                        if (terminator == nullptr || terminator == record.name) { valid = false; break; }
                        command.joint_names.emplace_back(record.name,
                            static_cast<const char*>(terminator) - record.name);
                        command.target_position_rad.push_back(record.position_rad);
                        command.target_velocity_rad_per_sec.push_back(record.velocity_rad_per_sec);
                    }
                    if (!valid) {
                        set_failure(response, Status::invalid_message, "joint command name is invalid");
                    } else {
                        error = adapter->command_joint_targets(command);
                        if (error.code != HardwareErrorCode::none) {
                            mark_adapter_failure(adapter, error, next_reconnect);
                            set_failure(response, Status::service_unavailable, error.detail.c_str());
                        } else {
                            constexpr char accepted[] = "command accepted by adapter";
                            response.payload_size = sizeof(accepted) - 1;
                            std::memcpy(response.payload, accepted, sizeof(accepted) - 1);
                        }
                    }
                }
            }
        } else if (request.operation == static_cast<std::uint32_t>(
                       asteroid::ipc::Operation::command_gripper)) {
            struct _client_info client{};
            const auto* caller = ConnectClientInfo(info.scoid, &client, 0) == 0 &&
                                 client.nd == ND_LOCAL_NODE
                ? identity_policy.find_uid(client.cred.euid) : nullptr;
            if (caller == nullptr || caller->name != "asteroid.safety" ||
                caller->permissions.count("hardware.command") == 0) {
                set_failure(response, Status::unauthorized,
                            "caller is not the configured safety service UID");
            } else if (request.payload_size != sizeof(asteroid::hardware::qnx::GripperCommandPayload)) {
                set_failure(response, Status::invalid_message,
                            "gripper command payload size is invalid");
            } else if (!adapter->capabilities().supports(
                           {asteroid::hardware::kGripperCommandCapability, 1})) {
                set_failure(response, Status::unsupported_operation,
                            "hardware adapter does not support gripper commands");
            } else {
                asteroid::hardware::qnx::GripperCommandPayload payload{};
                std::memcpy(&payload, request.payload, sizeof(payload));
                asteroid::hardware::GripperCommand command{};
                command.interface_version = payload.interface_version;
                command.trajectory_duration_ns = payload.trajectory_duration_ns;
                command.target_opening_meters = payload.target_opening_meters;
                asteroid::hardware::HardwareError invalid{};
                if (payload.reserved != 0 ||
                    !asteroid::hardware::validate_gripper_command(command, invalid)) {
                    set_failure(response, Status::invalid_message,
                                "gripper command metadata or target is invalid");
                } else {
                    error = adapter->command_gripper(command);
                    if (error.code != HardwareErrorCode::none) {
                        mark_adapter_failure(adapter, error, next_reconnect);
                        set_failure(response, Status::service_unavailable, error.detail.c_str());
                    } else {
                        constexpr char accepted[] = "gripper command accepted by adapter";
                        response.payload_size = sizeof(accepted) - 1;
                        std::memcpy(response.payload, accepted, sizeof(accepted) - 1);
                    }
                }
            }
        } else if (request.payload_size != 0 &&
                   request.operation != static_cast<std::uint32_t>(
                       asteroid::ipc::Operation::read_camera_frame_chunk)) {
            set_failure(response, Status::invalid_message, "request payload is invalid for operation");
        } else if (request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::health)) {
            if (!adapter) {
                constexpr char message[] = "degraded: simulator adapter disconnected; reconnect pending";
                response.payload_size = sizeof(message) - 1;
                std::memcpy(response.payload, message, sizeof(message) - 1);
            } else {
                JointState state{};
                error = adapter->read_joint_state(state);
                if (error.code != HardwareErrorCode::none) {
                    mark_adapter_failure(adapter, error, next_reconnect);
                    constexpr char message[] = "degraded: simulator adapter disconnected; reconnect pending";
                    response.payload_size = sizeof(message) - 1;
                    std::memcpy(response.payload, message, sizeof(message) - 1);
                } else {
                    constexpr char message[] = "healthy";
                    response.payload_size = sizeof(message) - 1;
                    std::memcpy(response.payload, message, sizeof(message) - 1);
                }
            }
        } else if (request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::shutdown)) {
            struct _client_info client{};
            const bool authorized = ConnectClientInfo(info.scoid, &client, 0) == 0 &&
                client.nd == ND_LOCAL_NODE && identity_policy.has_permission(
                    client.cred.euid, "service.manage");
            if (!authorized) {
                set_failure(response, Status::unauthorized, "caller may not stop hardware service");
            } else {
                constexpr char message[] = "stopping";
                response.payload_size = sizeof(message) - 1;
                std::memcpy(response.payload, message, sizeof(message) - 1);
                running = false;
            }
        } else if (request.operation == static_cast<std::uint32_t>(
                       asteroid::ipc::Operation::discover_capabilities)) {
            struct _client_info client{};
            if (ConnectClientInfo(info.scoid, &client, 0) != 0 || client.nd != ND_LOCAL_NODE ||
                !identity_policy.has_permission(client.cred.euid, "hardware.capabilities.read")) {
                set_failure(response, Status::unauthorized, "caller may not read hardware capabilities");
            } else {
            asteroid::hardware::qnx::CapabilityList list{};
            const auto& capabilities = adapter->capabilities();
            if (capabilities.provided.size() > asteroid::hardware::qnx::kMaximumCapabilities) {
                set_failure(response, Status::invalid_message, "capability count exceeds IPC schema");
            } else {
                list.schema_version = capabilities.schema_version;
                list.count = static_cast<std::uint32_t>(capabilities.provided.size());
                bool valid = true;
                for (std::size_t index = 0; index < capabilities.provided.size(); ++index) {
                    valid &= copy_wire_name(list.entries[index].id, capabilities.provided[index].id);
                    list.entries[index].interface_version = capabilities.provided[index].interface_version;
                }
                if (!valid) {
                    set_failure(response, Status::invalid_message, "capability identifier exceeds IPC schema");
                } else {
                    response.payload_size = sizeof(list);
                    std::memcpy(response.payload, &list, sizeof(list));
                }
            }
            }
        } else if (request.operation == static_cast<std::uint32_t>(
                       asteroid::ipc::Operation::read_joint_state)) {
            struct _client_info client{};
            if (ConnectClientInfo(info.scoid, &client, 0) != 0 || client.nd != ND_LOCAL_NODE ||
                !identity_policy.has_permission(client.cred.euid, "joint_state.read")) {
                set_failure(response, Status::unauthorized, "caller may not read joint state");
            } else {
            JointState state{};
            error = adapter->read_joint_state(state);
            if (error.code != HardwareErrorCode::none) {
                mark_adapter_failure(adapter, error, next_reconnect);
                set_failure(response, Status::service_unavailable, error.detail.c_str());
            } else if (state.joint_names.size() > asteroid::hardware::qnx::kMaximumJoints) {
                set_failure(response, Status::invalid_message, "joint count exceeds IPC schema");
            } else {
                asteroid::hardware::qnx::JointStatePayload payload{};
                payload.interface_version = state.interface_version;
                payload.sample_time_monotonic_ns = state.sample_time_monotonic_ns;
                payload.count = static_cast<std::uint32_t>(state.joint_names.size());
                bool valid = copy_wire_name(payload.coordinate_frame, state.coordinate_frame);
                for (std::size_t index = 0; index < state.joint_names.size(); ++index) {
                    valid &= copy_wire_name(payload.joints[index].name, state.joint_names[index]);
                    payload.joints[index].position_rad = state.position_rad[index];
                    payload.joints[index].velocity_rad_per_sec = state.velocity_rad_per_sec[index];
                }
                if (!valid) {
                    set_failure(response, Status::invalid_message, "joint name exceeds IPC schema");
                } else {
                    response.payload_size = sizeof(payload);
                    std::memcpy(response.payload, &payload, sizeof(payload));
                }
            }
            }
        } else if (request.operation == static_cast<std::uint32_t>(
                       asteroid::ipc::Operation::read_gripper_state)) {
            struct _client_info client{};
            if (ConnectClientInfo(info.scoid, &client, 0) != 0 || client.nd != ND_LOCAL_NODE ||
                !identity_policy.has_permission(client.cred.euid, "gripper.read")) {
                set_failure(response, Status::unauthorized, "caller may not read gripper state");
            } else if (!adapter->capabilities().supports(
                           {asteroid::hardware::kGripperCapability, 1})) {
                set_failure(response, Status::unsupported_operation,
                            "hardware adapter does not support gripper state");
            } else {
            asteroid::hardware::GripperState state{};
            error = adapter->read_gripper_state(state);
            if (error.code != HardwareErrorCode::none) {
                mark_adapter_failure(adapter, error, next_reconnect);
                set_failure(response, Status::service_unavailable, error.detail.c_str());
            } else {
                asteroid::hardware::qnx::GripperStatePayload payload{};
                payload.interface_version = state.interface_version;
                payload.sample_time_monotonic_ns = state.sample_time_monotonic_ns;
                payload.opening_meters = state.opening_meters;
                payload.effort_newtons = state.effort_newtons;
                response.payload_size = sizeof(payload);
                std::memcpy(response.payload, &payload, sizeof(payload));
            }
            }
        } else if (request.operation == static_cast<std::uint32_t>(
                       asteroid::ipc::Operation::read_camera_frame_chunk)) {
            struct _client_info client{};
            if (ConnectClientInfo(info.scoid, &client, 0) != 0 ||
                client.nd != ND_LOCAL_NODE ||
                !identity_policy.has_permission(client.cred.euid, "camera.read")) {
                set_failure(response, Status::unauthorized,
                            "caller may not read camera frames");
            } else if (request.payload_size !=
                       sizeof(asteroid::hardware::qnx::CameraFrameChunkRequest)) {
                set_failure(response, Status::invalid_message,
                            "camera frame request payload is invalid");
            } else if (!adapter->capabilities().supports(
                           {asteroid::hardware::kCameraFrameCapability, 1})) {
                set_failure(response, Status::unsupported_operation,
                            "hardware adapter does not provide camera.frame@1");
            } else {
                asteroid::hardware::qnx::CameraFrameChunkRequest chunk_request{};
                std::memcpy(&chunk_request, request.payload, sizeof(chunk_request));
                const auto now = std::chrono::steady_clock::now();
                if (chunk_request.frame_id == 0) {
                    if (chunk_request.offset != 0) {
                        set_failure(response, Status::invalid_message,
                                    "new camera frame must start at offset zero");
                    } else {
                        asteroid::hardware::CameraFrame frame{};
                        error = adapter->read_camera_frame(frame);
                        if (error.code != HardwareErrorCode::none) {
                            mark_adapter_failure(adapter, error, next_reconnect);
                            set_failure(response, Status::service_unavailable,
                                        error.detail.c_str());
                        } else if (frame.interface_version != 1 ||
                                   frame.data.empty() ||
                                   frame.data.size() > 4 * 1024 * 1024 ||
                                   frame.media_type != "image/png" ||
                                   frame.camera_id.empty() ||
                                   frame.camera_id.size() >= asteroid::hardware::qnx::kIdentifierBytes) {
                            set_failure(response, Status::invalid_message,
                                        "hardware adapter returned an invalid camera frame");
                        } else {
                            cached_camera_frame = std::move(frame);
                            cached_camera_frame_id = next_camera_frame_id++;
                            if (next_camera_frame_id == 0) next_camera_frame_id = 1;
                            camera_frame_expires = now + std::chrono::seconds(30);
                            chunk_request.frame_id = cached_camera_frame_id;
                        }
                    }
                }
                if (response.status == static_cast<std::uint32_t>(Status::ok)) {
                    if (chunk_request.frame_id != cached_camera_frame_id ||
                        now > camera_frame_expires ||
                        chunk_request.offset > cached_camera_frame.data.size()) {
                        set_failure(response, Status::invalid_message,
                                    "camera frame id or offset is invalid or expired");
                    } else {
                        asteroid::hardware::qnx::CameraFrameChunkPayload payload{};
                        payload.frame_id = cached_camera_frame_id;
                        payload.total_size = static_cast<std::uint32_t>(
                            cached_camera_frame.data.size());
                        payload.offset = chunk_request.offset;
                        payload.sample_time_monotonic_ns =
                            cached_camera_frame.sample_time_monotonic_ns;
                        const std::size_t remaining =
                            cached_camera_frame.data.size() - chunk_request.offset;
                        payload.chunk_size = static_cast<std::uint32_t>(std::min(
                            remaining, asteroid::hardware::qnx::kCameraFrameChunkBytes));
                        if (!copy_wire_name(payload.camera_id, cached_camera_frame.camera_id) ||
                            !copy_wire_name(payload.media_type, cached_camera_frame.media_type)) {
                            set_failure(response, Status::invalid_message,
                                        "camera metadata exceeds the IPC schema");
                        } else {
                            std::copy_n(
                                cached_camera_frame.data.data() + chunk_request.offset,
                                payload.chunk_size, payload.bytes);
                            response.payload_size = sizeof(payload);
                            std::memcpy(response.payload, &payload, sizeof(payload));
                        }
                    }
                }
            }
        } else {
            set_failure(response, Status::unsupported_operation, "unsupported hardware operation");
        }

        const int reply_result = MsgReply(receive_id, EOK, &response, sizeof(response));
        if (reply_result == -1) {
            asteroid::log(asteroid::LogLevel::warning, "hardware-service", "MsgReply failed");
        }
    }

    name_detach(attachment, 0);
    asteroid::log(asteroid::LogLevel::info, "hardware-service", "stopped");
    return EXIT_SUCCESS;
}
