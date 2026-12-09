#include "asteroid/hardware/virtual_reference_adapter.hpp"

#include <cassert>
#include <cmath>
#include <string>
#include <vector>

int main() {
    using namespace asteroid::hardware;

    VirtualReferenceAdapter adapter(
        {"left_shoulder_pitch", "left_elbow"},
        {"left_gripper_left", "left_gripper_right"},
        "base");

    JointState before{};
    assert(adapter.read_joint_state(before).code == HardwareErrorCode::none);
    assert(before.position_rad == std::vector<double>({0.0, 0.0}));

    JointCommand command{};
    command.trajectory_duration_ns = 5'000'000'000ULL;
    command.joint_names = {"left_shoulder_pitch", "left_elbow"};
    command.target_position_rad = {0.12, 0.12};
    command.target_velocity_rad_per_sec = {0.0, 0.0};
    assert(adapter.command_joint_targets(command).code == HardwareErrorCode::none);

    JointState after{};
    assert(adapter.read_joint_state(after).code == HardwareErrorCode::none);
    assert(after.position_rad == std::vector<double>({0.12, 0.12}));
    assert(after.velocity_rad_per_sec == std::vector<double>({0.0, 0.0}));

    command.joint_names = {"unknown_joint"};
    command.target_position_rad = {0.0};
    command.target_velocity_rad_per_sec = {0.0};
    assert(adapter.command_joint_targets(command).code ==
           HardwareErrorCode::malformed_state);
    assert(adapter.read_joint_state(after).code == HardwareErrorCode::none);
    assert(after.position_rad == std::vector<double>({0.12, 0.12}));

    GripperCommand gripper_command{};
    gripper_command.trajectory_duration_ns = 1'000'000'000ULL;
    gripper_command.target_opening_meters = 0.05;
    assert(adapter.command_gripper(gripper_command).code == HardwareErrorCode::none);
    GripperState gripper{};
    assert(adapter.read_gripper_state(gripper).code == HardwareErrorCode::none);
    assert(std::abs(gripper.opening_meters - 0.05) < 1e-12);
    assert(gripper.effort_newtons == 0.0);

    return 0;
}
