#include "asteroid/hardware/capabilities.hpp"
#include "asteroid/hardware/qnx_payloads.hpp"
#include "asteroid/ipc/qnx_client.hpp"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

namespace {

bool copy_name(const char* source, std::string& destination) {
    std::size_t length = 0;
    while (length < asteroid::hardware::qnx::kIdentifierBytes && source[length] != '\0') {
        ++length;
    }
    if (length == 0 || length == asteroid::hardware::qnx::kIdentifierBytes) {
        return false;
    }
    destination.assign(source, length);
    return true;
}

bool call(asteroid::ipc::Operation operation, asteroid::ipc::Response& response) {
    return asteroid::ipc::send_request(operation, "", response,
                                       asteroid::ipc::kHardwareServiceName);
}

}  // namespace

int main(int argc, char** argv) {
    const bool shutdown_after_read = argc == 2 && std::strcmp(argv[1], "--shutdown") == 0;
    if (argc > 2 || (argc == 2 && !shutdown_after_read)) {
        std::cerr << "usage: asteroid_hardware_probe [--shutdown]\n";
        return EXIT_FAILURE;
    }

    asteroid::ipc::Response response{};
    if (!call(asteroid::ipc::Operation::discover_capabilities, response) ||
        response.payload_size != sizeof(asteroid::hardware::qnx::CapabilityList)) {
        std::cerr << "capability query failed or returned an invalid payload\n";
        return EXIT_FAILURE;
    }
    asteroid::hardware::qnx::CapabilityList capabilities{};
    std::memcpy(&capabilities, response.payload, sizeof(capabilities));
    if (capabilities.schema_version != asteroid::hardware::kCapabilitySchemaVersion ||
        capabilities.count > asteroid::hardware::qnx::kMaximumCapabilities) {
        std::cerr << "invalid hardware capability list\n";
        return EXIT_FAILURE;
    }
    std::cout << "Capabilities:";
    bool has_gripper_state = false;
    for (std::uint32_t index = 0; index < capabilities.count; ++index) {
        std::string id;
        if (!copy_name(capabilities.entries[index].id, id)) {
            std::cerr << "\ninvalid capability identifier\n";
            return EXIT_FAILURE;
        }
        std::cout << ' ' << id << '@' << capabilities.entries[index].interface_version;
        has_gripper_state |= id == asteroid::hardware::kGripperCapability &&
            capabilities.entries[index].interface_version == 1;
    }
    std::cout << '\n';

    if (!call(asteroid::ipc::Operation::read_joint_state, response) ||
        response.payload_size != sizeof(asteroid::hardware::qnx::JointStatePayload)) {
        std::cerr << "joint state query failed or returned an invalid payload\n";
        return EXIT_FAILURE;
    }
    asteroid::hardware::qnx::JointStatePayload wire_state{};
    std::memcpy(&wire_state, response.payload, sizeof(wire_state));
    if (wire_state.count > asteroid::hardware::qnx::kMaximumJoints) {
        std::cerr << "invalid joint count\n";
        return EXIT_FAILURE;
    }
    asteroid::hardware::JointState state{};
    state.interface_version = wire_state.interface_version;
    state.sample_time_monotonic_ns = wire_state.sample_time_monotonic_ns;
    if (!copy_name(wire_state.coordinate_frame, state.coordinate_frame)) {
        std::cerr << "invalid joint coordinate frame\n";
        return EXIT_FAILURE;
    }
    for (std::uint32_t index = 0; index < wire_state.count; ++index) {
        std::string name;
        if (!copy_name(wire_state.joints[index].name, name)) {
            std::cerr << "invalid joint name\n";
            return EXIT_FAILURE;
        }
        state.joint_names.push_back(name);
        state.position_rad.push_back(wire_state.joints[index].position_rad);
        state.velocity_rad_per_sec.push_back(wire_state.joints[index].velocity_rad_per_sec);
    }
    asteroid::hardware::HardwareError state_error{};
    if (!asteroid::hardware::validate_joint_state(state, state_error)) {
        std::cerr << "malformed joint state: " << state_error.detail << '\n';
        return EXIT_FAILURE;
    }
    for (std::size_t index = 0; index < state.joint_names.size(); ++index) {
        std::cout << state.joint_names[index] << " position_rad=" << state.position_rad[index]
                  << " velocity_rad_per_sec=" << state.velocity_rad_per_sec[index] << '\n';
    }

    if (has_gripper_state) {
        if (!call(asteroid::ipc::Operation::read_gripper_state, response) ||
            response.payload_size != sizeof(asteroid::hardware::qnx::GripperStatePayload)) {
            std::cerr << "gripper state query failed or returned an invalid payload\n";
            return EXIT_FAILURE;
        }
        asteroid::hardware::qnx::GripperStatePayload gripper{};
        std::memcpy(&gripper, response.payload, sizeof(gripper));
        std::cout << "Gripper opening_meters=" << gripper.opening_meters
                  << " effort_newtons=" << gripper.effort_newtons << '\n';
    } else {
        std::cout << "Gripper state: unsupported by this adapter\n";
    }

    if (shutdown_after_read) {
        if (!call(asteroid::ipc::Operation::shutdown, response)) {
            std::cerr << "hardware service shutdown request failed\n";
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}
