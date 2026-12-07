#include "asteroid/hardware/mujoco_tcp_adapter.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>

namespace {

bool parse_port(const char* text, std::uint16_t& port) {
    if (text == nullptr || *text == '\0') {
        return false;
    }
    char* end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (end == text || *end != '\0' || value < 1 || value > 65535) {
        return false;
    }
    port = static_cast<std::uint16_t>(value);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: asteroid_simulator_probe <bridge-host> <bridge-port>\n";
        return EXIT_FAILURE;
    }

    std::uint16_t port = 0;
    if (!parse_port(argv[2], port)) {
        std::cerr << "invalid bridge port\n";
        return EXIT_FAILURE;
    }

    asteroid::hardware::HardwareError error{};
    auto adapter = asteroid::hardware::MujocoTcpAdapter::connect(argv[1], port, error);
    if (!adapter) {
        std::cerr << "simulator adapter connection failed: " << error.detail << '\n';
        return EXIT_FAILURE;
    }

    std::cout << "Capabilities:";
    const auto& capability_set = adapter->capabilities();
    for (const auto& capability : capability_set.provided) {
        std::cout << ' ' << capability.id << "@" << capability.interface_version;
    }
    std::cout << '\n';

    asteroid::hardware::JointState joints{};
    error = adapter->read_joint_state(joints);
    if (error.code != asteroid::hardware::HardwareErrorCode::none) {
        std::cerr << "joint state read failed: " << error.detail << '\n';
        return EXIT_FAILURE;
    }
    std::cout << "Joint state frame=" << joints.coordinate_frame
              << " sample_monotonic_ns=" << joints.sample_time_monotonic_ns << '\n';
    for (std::size_t index = 0; index < joints.joint_names.size(); ++index) {
        std::cout << "  " << joints.joint_names[index]
                  << " position_rad=" << joints.position_rad[index]
                  << " velocity_rad_per_sec=" << joints.velocity_rad_per_sec[index] << '\n';
    }

    if (capability_set.supports({asteroid::hardware::kGripperCapability, 1})) {
        asteroid::hardware::GripperState gripper{};
        error = adapter->read_gripper_state(gripper);
        if (error.code != asteroid::hardware::HardwareErrorCode::none) {
            std::cerr << "gripper state read failed: " << error.detail << '\n';
            return EXIT_FAILURE;
        }
        std::cout << "Gripper opening_meters=" << gripper.opening_meters
                  << " effort_newtons=" << gripper.effort_newtons
                  << " (effort is unmeasured by this model)\n";
    } else {
        std::cout << "Gripper state: unsupported by this adapter\n";
    }
    return EXIT_SUCCESS;
}
