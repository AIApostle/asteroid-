#include "asteroid/hardware/qnx_payloads.hpp"
#include "asteroid/hardware/virtual_reference_adapter.hpp"
#include "asteroid/ipc/protocol.hpp"
#include "asteroid/json.hpp"
#include "asteroid/security/identity_policy.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <unistd.h>

namespace {

using asteroid::hardware::HardwareAdapter;
using asteroid::hardware::HardwareError;
using asteroid::hardware::HardwareErrorCode;
using asteroid::ipc::Operation;
using asteroid::ipc::Request;
using asteroid::ipc::Response;
using asteroid::ipc::Status;

union ReceiveBuffer {
    Request request;
    _pulse pulse;
};

Response make_response(const Request& request) {
    Response response{};
    response.protocol_version = asteroid::ipc::kProtocolVersion;
    response.status = static_cast<std::uint32_t>(Status::ok);
    response.request_id = request.request_id;
    response.service_pid = static_cast<std::uint32_t>(getpid());
    return response;
}

void fail(Response& response, Status status, const char* message) {
    response.status = static_cast<std::uint32_t>(status);
    const auto length = std::min<std::size_t>(
        std::strlen(message), asteroid::ipc::kPayloadCapacity);
    response.payload_size = static_cast<std::uint32_t>(length);
    std::memcpy(response.payload, message, length);
}

bool copy_name(char (&destination)[asteroid::hardware::qnx::kIdentifierBytes],
               const std::string& source) {
    if (source.empty() || source.size() >= sizeof(destination)) {
        return false;
    }
    std::memcpy(destination, source.data(), source.size());
    return true;
}

bool load_profile(const std::string& path, asteroid::json::RobotProfileContract& profile,
                  std::string& error) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "could not open robot profile";
        return false;
    }
    input.seekg(0, std::ios::end);
    const std::streamoff size = input.tellg();
    if (size <= 0 || size > 1024 * 1024) {
        error = "robot profile must be between 1 byte and 1 MiB";
        return false;
    }
    input.seekg(0, std::ios::beg);
    std::string content(static_cast<std::size_t>(size), '\0');
    if (!input.read(content.data(), static_cast<std::streamsize>(size))) {
        error = "could not read robot profile";
        return false;
    }
    if (!asteroid::json::read_robot_profile(content, profile, error)) {
        return false;
    }
    if (profile.robot_id != "asteroid.humanoid.reference" ||
        profile.adapter_id != "asteroid.virtual.reference" ||
        profile.adapter_interface_version != 1) {
        error = "virtual hardware service only supports asteroid.humanoid.reference";
        return false;
    }
    return true;
}

bool load_adapter(const asteroid::json::RobotProfileContract& profile,
                  std::unique_ptr<HardwareAdapter>& adapter, std::string& error) {
    const bool camera_enabled = std::any_of(
        profile.capabilities.begin(), profile.capabilities.end(),
        [](const auto& capability) {
            return capability.id == asteroid::hardware::kCameraFrameCapability &&
                   capability.interface_version == 1;
        });
    auto virtual_adapter = std::make_unique<asteroid::hardware::VirtualReferenceAdapter>(
        profile.controlled_joints, profile.gripper_joints, "base", camera_enabled);
    HardwareError capability_error{};
    if (!asteroid::hardware::validate_capabilities(
            virtual_adapter->capabilities(), capability_error)) {
        error = capability_error.detail;
        return false;
    }
    if (virtual_adapter->capabilities().provided.size() != profile.capabilities.size()) {
        error = "virtual adapter capability count does not match the robot profile";
        return false;
    }
    for (const auto& capability : profile.capabilities) {
        if (!virtual_adapter->capabilities().supports(
                {capability.id, capability.interface_version})) {
            error = "virtual adapter does not provide profile capability " + capability.id;
            return false;
        }
    }
    adapter = std::move(virtual_adapter);
    return true;
}

const asteroid::security::Principal* caller_for(
    const _msg_info& info, const asteroid::security::IdentityPolicy& identities) {
    struct _client_info client {};
    if (ConnectClientInfo(info.scoid, &client, 0) != 0 ||
        client.nd != ND_LOCAL_NODE) {
        return nullptr;
    }
    return identities.find_uid(client.cred.euid);
}

bool has_permission(const _msg_info& info,
                    const asteroid::security::IdentityPolicy& identities,
                    const char* permission) {
    const auto* caller = caller_for(info, identities);
    return caller != nullptr && caller->permissions.count(permission) != 0;
}

struct CameraFrameCache {
    asteroid::hardware::CameraFrame frame{};
    std::uint32_t frame_id{0};
    std::uint32_t next_frame_id{1};
    std::chrono::steady_clock::time_point expires{};
};

bool process_request(const Request& request, const _msg_info& info,
                     const asteroid::security::IdentityPolicy& identities,
                     HardwareAdapter& adapter, Response& response, bool& running,
                     CameraFrameCache& camera_cache) {
    if (request.payload_size > sizeof(request.payload)) {
        fail(response, Status::invalid_message, "request payload is invalid");
        return true;
    }
    if (request.protocol_version != asteroid::ipc::kProtocolVersion) {
        fail(response, Status::unsupported_version, "unsupported protocol version");
        return true;
    }
    if (request.operation == static_cast<std::uint32_t>(Operation::health)) {
        constexpr char healthy[] = "healthy: virtual reference state; no physics";
        response.payload_size = sizeof(healthy) - 1;
        std::memcpy(response.payload, healthy, sizeof(healthy) - 1);
        return true;
    }
    if (request.operation == static_cast<std::uint32_t>(Operation::shutdown)) {
        if (request.payload_size != 0 ||
            !has_permission(info, identities, "service.manage")) {
            fail(response, Status::unauthorized, "caller may not stop hardware service");
        } else {
            constexpr char stopping[] = "stopping";
            response.payload_size = sizeof(stopping) - 1;
            std::memcpy(response.payload, stopping, sizeof(stopping) - 1);
            running = false;
        }
        return true;
    }
    if (request.operation == static_cast<std::uint32_t>(Operation::discover_capabilities)) {
        if (request.payload_size != 0 ||
            !has_permission(info, identities, "hardware.capabilities.read")) {
            fail(response, Status::unauthorized, "caller may not read hardware capabilities");
            return true;
        }
        const auto& capabilities = adapter.capabilities();
        if (capabilities.provided.size() >
            asteroid::hardware::qnx::kMaximumCapabilities) {
            fail(response, Status::invalid_message, "capability count exceeds IPC schema");
            return true;
        }
        asteroid::hardware::qnx::CapabilityList list{};
        list.schema_version = capabilities.schema_version;
        list.count = static_cast<std::uint32_t>(capabilities.provided.size());
        bool valid = true;
        for (std::size_t index = 0; index < capabilities.provided.size(); ++index) {
            valid &= copy_name(list.entries[index].id, capabilities.provided[index].id);
            list.entries[index].interface_version =
                capabilities.provided[index].interface_version;
        }
        if (!valid) {
            fail(response, Status::invalid_message,
                 "capability identifier exceeds IPC schema");
        } else {
            response.payload_size = sizeof(list);
            std::memcpy(response.payload, &list, sizeof(list));
        }
        return true;
    }
    if (request.operation == static_cast<std::uint32_t>(Operation::read_joint_state)) {
        if (request.payload_size != 0 ||
            !has_permission(info, identities, "joint_state.read")) {
            fail(response, Status::unauthorized, "caller may not read joint state");
            return true;
        }
        asteroid::hardware::JointState state{};
        const HardwareError error = adapter.read_joint_state(state);
        if (error.code != HardwareErrorCode::none) {
            fail(response, Status::service_unavailable, error.detail.c_str());
            return true;
        }
        if (state.joint_names.size() > asteroid::hardware::qnx::kMaximumJoints) {
            fail(response, Status::invalid_message, "joint count exceeds IPC schema");
            return true;
        }
        asteroid::hardware::qnx::JointStatePayload payload{};
        payload.interface_version = state.interface_version;
        payload.sample_time_monotonic_ns = state.sample_time_monotonic_ns;
        payload.count = static_cast<std::uint32_t>(state.joint_names.size());
        bool valid = copy_name(payload.coordinate_frame, state.coordinate_frame);
        for (std::size_t index = 0; index < state.joint_names.size(); ++index) {
            valid &= copy_name(payload.joints[index].name, state.joint_names[index]);
            payload.joints[index].position_rad = state.position_rad[index];
            payload.joints[index].velocity_rad_per_sec = state.velocity_rad_per_sec[index];
        }
        if (!valid) {
            fail(response, Status::invalid_message, "joint name exceeds IPC schema");
        } else {
            response.payload_size = sizeof(payload);
            std::memcpy(response.payload, &payload, sizeof(payload));
        }
        return true;
    }
    if (request.operation == static_cast<std::uint32_t>(Operation::read_gripper_state)) {
        if (request.payload_size != 0 ||
            !has_permission(info, identities, "gripper.read")) {
            fail(response, Status::unauthorized, "caller may not read gripper state");
            return true;
        }
        asteroid::hardware::GripperState state{};
        const HardwareError error = adapter.read_gripper_state(state);
        if (error.code != HardwareErrorCode::none) {
            fail(response, Status::unsupported_operation, error.detail.c_str());
            return true;
        }
        asteroid::hardware::qnx::GripperStatePayload payload{};
        payload.interface_version = state.interface_version;
        payload.sample_time_monotonic_ns = state.sample_time_monotonic_ns;
        payload.opening_meters = state.opening_meters;
        payload.effort_newtons = state.effort_newtons;
        response.payload_size = sizeof(payload);
        std::memcpy(response.payload, &payload, sizeof(payload));
        return true;
    }
    if (request.operation ==
        static_cast<std::uint32_t>(Operation::read_camera_frame_chunk)) {
        if (!has_permission(info, identities, "camera.read")) {
            fail(response, Status::unauthorized, "caller may not read camera frames");
            return true;
        }
        using ChunkRequest = asteroid::hardware::qnx::CameraFrameChunkRequest;
        using ChunkPayload = asteroid::hardware::qnx::CameraFrameChunkPayload;
        if (request.payload_size != sizeof(ChunkRequest)) {
            fail(response, Status::invalid_message,
                 "camera frame request payload is invalid");
            return true;
        }
        if (!adapter.capabilities().supports(
                {asteroid::hardware::kCameraFrameCapability, 1})) {
            fail(response, Status::unsupported_operation,
                 "hardware adapter does not provide camera.frame@1");
            return true;
        }

        ChunkRequest chunk_request{};
        std::memcpy(&chunk_request, request.payload, sizeof(chunk_request));
        const auto now = std::chrono::steady_clock::now();
        if (chunk_request.frame_id == 0) {
            if (chunk_request.offset != 0) {
                fail(response, Status::invalid_message,
                     "new camera frame must start at offset zero");
                return true;
            }
            asteroid::hardware::CameraFrame frame{};
            const HardwareError error = adapter.read_camera_frame(frame);
            if (error.code != HardwareErrorCode::none) {
                fail(response, Status::service_unavailable, error.detail.c_str());
                return true;
            }
            if (frame.interface_version != 1 || frame.data.empty() ||
                frame.data.size() > 4 * 1024 * 1024 ||
                frame.media_type != "image/png" || frame.camera_id.empty() ||
                frame.camera_id.size() >=
                    asteroid::hardware::qnx::kIdentifierBytes) {
                fail(response, Status::invalid_message,
                     "hardware adapter returned an invalid camera frame");
                return true;
            }
            camera_cache.frame = std::move(frame);
            camera_cache.frame_id = camera_cache.next_frame_id++;
            if (camera_cache.next_frame_id == 0) {
                camera_cache.next_frame_id = 1;
            }
            camera_cache.expires = now + std::chrono::seconds(30);
            chunk_request.frame_id = camera_cache.frame_id;
        }

        if (chunk_request.frame_id != camera_cache.frame_id ||
            now > camera_cache.expires ||
            chunk_request.offset >= camera_cache.frame.data.size()) {
            fail(response, Status::invalid_message,
                 "camera frame id or offset is invalid or expired");
            return true;
        }

        ChunkPayload payload{};
        payload.frame_id = camera_cache.frame_id;
        payload.total_size =
            static_cast<std::uint32_t>(camera_cache.frame.data.size());
        payload.offset = chunk_request.offset;
        payload.sample_time_monotonic_ns =
            camera_cache.frame.sample_time_monotonic_ns;
        const std::size_t remaining =
            camera_cache.frame.data.size() - chunk_request.offset;
        payload.chunk_size = static_cast<std::uint32_t>(std::min(
            remaining, asteroid::hardware::qnx::kCameraFrameChunkBytes));
        if (!copy_name(payload.camera_id, camera_cache.frame.camera_id) ||
            !copy_name(payload.media_type, camera_cache.frame.media_type)) {
            fail(response, Status::invalid_message,
                 "camera metadata exceeds the IPC schema");
            return true;
        }
        std::copy_n(camera_cache.frame.data.data() + chunk_request.offset,
                    payload.chunk_size, payload.bytes);
        response.payload_size = sizeof(payload);
        std::memcpy(response.payload, &payload, sizeof(payload));
        return true;
    }
    if (request.operation == static_cast<std::uint32_t>(Operation::command_joint_targets)) {
        if (!has_permission(info, identities, "hardware.command")) {
            fail(response, Status::unauthorized,
                 "caller is not the configured Safety service UID");
            return true;
        }
        if (request.payload_size != sizeof(asteroid::hardware::qnx::JointCommandPayload)) {
            fail(response, Status::invalid_message, "joint command payload size is invalid");
            return true;
        }
        asteroid::hardware::qnx::JointCommandPayload payload{};
        std::memcpy(&payload, request.payload, sizeof(payload));
        if (payload.interface_version != 1 || payload.count == 0 ||
            payload.count > asteroid::hardware::qnx::kMaximumJoints ||
            payload.trajectory_duration_ns == 0 ||
            payload.trajectory_duration_ns > 60'000'000'000ULL) {
            fail(response, Status::invalid_message, "joint command metadata is invalid");
            return true;
        }
        asteroid::hardware::JointCommand command{};
        command.interface_version = payload.interface_version;
        command.trajectory_duration_ns = payload.trajectory_duration_ns;
        for (std::uint32_t index = 0; index < payload.count; ++index) {
            const auto& joint = payload.joints[index];
            const auto* end = static_cast<const char*>(
                std::memchr(joint.name, '\0', sizeof(joint.name)));
            if (end == nullptr || end == joint.name) {
                fail(response, Status::invalid_message, "joint command name is invalid");
                return true;
            }
            command.joint_names.emplace_back(joint.name, end - joint.name);
            command.target_position_rad.push_back(joint.position_rad);
            command.target_velocity_rad_per_sec.push_back(joint.velocity_rad_per_sec);
        }
        const HardwareError error = adapter.command_joint_targets(command);
        if (error.code != HardwareErrorCode::none) {
            fail(response, Status::invalid_message, error.detail.c_str());
        } else {
            constexpr char accepted[] = "virtual state updated after Safety approval";
            response.payload_size = sizeof(accepted) - 1;
            std::memcpy(response.payload, accepted, sizeof(accepted) - 1);
        }
        return true;
    }
    if (request.operation == static_cast<std::uint32_t>(Operation::command_gripper)) {
        if (!has_permission(info, identities, "hardware.command")) {
            fail(response, Status::unauthorized,
                 "caller is not the configured Safety service UID");
            return true;
        }
        if (request.payload_size != sizeof(asteroid::hardware::qnx::GripperCommandPayload)) {
            fail(response, Status::invalid_message, "gripper command payload size is invalid");
            return true;
        }
        asteroid::hardware::qnx::GripperCommandPayload payload{};
        std::memcpy(&payload, request.payload, sizeof(payload));
        asteroid::hardware::GripperCommand command{};
        command.interface_version = payload.interface_version;
        command.trajectory_duration_ns = payload.trajectory_duration_ns;
        command.target_opening_meters = payload.target_opening_meters;
        HardwareError validation_error{};
        if (payload.reserved != 0 ||
            !asteroid::hardware::validate_gripper_command(command, validation_error)) {
            fail(response, Status::invalid_message, "gripper command metadata is invalid");
            return true;
        }
        const HardwareError error = adapter.command_gripper(command);
        if (error.code != HardwareErrorCode::none) {
            fail(response, Status::invalid_message, error.detail.c_str());
        } else {
            constexpr char accepted[] = "virtual gripper state updated after Safety approval";
            response.payload_size = sizeof(accepted) - 1;
            std::memcpy(response.payload, accepted, sizeof(accepted) - 1);
        }
        return true;
    }
    if (request.payload_size != 0) {
        fail(response, Status::invalid_message, "request payload is invalid for operation");
        return true;
    }
    fail(response, Status::unsupported_operation, "unsupported hardware operation");
    return true;
}

bool parse_arguments(int argc, char** argv, std::string& profile_path,
                     std::string& identity_policy_path) {
    if (argc != 5 || std::strcmp(argv[1], "--profile") != 0 ||
        std::strcmp(argv[3], "--identity-policy") != 0) {
        return false;
    }
    profile_path = argv[2];
    identity_policy_path = argv[4];
    return !profile_path.empty() && !identity_policy_path.empty();
}

}  // namespace

int main(int argc, char** argv) {
    std::string profile_path;
    std::string identity_policy_path;
    if (!parse_arguments(argc, argv, profile_path, identity_policy_path)) {
        std::cerr << "usage: asteroid_virtual_hardware_service --profile <path> "
                     "--identity-policy <path>\n";
        return EXIT_FAILURE;
    }

    asteroid::json::RobotProfileContract profile{};
    std::string error;
    if (!load_profile(profile_path, profile, error)) {
        std::cerr << "virtual-hardware-service: " << error << '\n';
        return EXIT_FAILURE;
    }
    std::unique_ptr<HardwareAdapter> adapter;
    if (!load_adapter(profile, adapter, error)) {
        std::cerr << "virtual-hardware-service: " << error << '\n';
        return EXIT_FAILURE;
    }

    asteroid::security::IdentityPolicy identities;
    if (!identities.load(identity_policy_path, error)) {
        std::cerr << "virtual-hardware-service: " << error << '\n';
        return EXIT_FAILURE;
    }
    const auto* service = identities.find_uid(geteuid());
    if (service == nullptr || service->name != "asteroid.hardware") {
        std::cerr << "virtual-hardware-service: must run as asteroid.hardware\n";
        return EXIT_FAILURE;
    }

    name_attach_t* attachment =
        name_attach(nullptr, asteroid::ipc::kHardwareServiceName, 0);
    if (attachment == nullptr) {
        std::cerr << "virtual-hardware-service: name_attach failed\n";
        return EXIT_FAILURE;
    }

    std::cerr << "virtual-hardware-service: ready; no physics or physical actuators\n";
    CameraFrameCache camera_cache{};
    bool running = true;
    while (running) {
        ReceiveBuffer received{};
        _msg_info info{};
        const rcvid_t receive_id =
            MsgReceive(attachment->chid, &received, sizeof(received), &info);
        if (receive_id == -1) {
            if (errno == EINTR) {
                continue;
            }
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
        Response response = make_response(request);
        if (info.msglen != sizeof(request)) {
            fail(response, Status::invalid_message, "request size is invalid");
        } else {
            process_request(request, info, identities, *adapter, response, running,
                            camera_cache);
        }
        if (MsgReply(receive_id, EOK, &response, sizeof(response)) == -1) {
            std::cerr << "virtual-hardware-service: MsgReply failed\n";
        }
    }

    name_detach(attachment, 0);
    std::cerr << "virtual-hardware-service: stopped\n";
    return EXIT_SUCCESS;
}
