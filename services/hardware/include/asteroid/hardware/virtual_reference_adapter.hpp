#pragma once

#include "asteroid/hardware/capabilities.hpp"

#include <string>
#include <vector>

namespace asteroid::hardware {

class VirtualReferenceAdapter final : public HardwareAdapter {
public:
    VirtualReferenceAdapter(std::vector<std::string> joint_names,
                            std::vector<std::string> gripper_joint_names,
                            std::string coordinate_frame,
                            bool camera_enabled = false);

    const CapabilitySet& capabilities() const override;
    HardwareError read_joint_state(JointState& state) override;
    HardwareError read_gripper_state(GripperState& state) override;
    HardwareError read_camera_frame(CameraFrame& frame) override;
    HardwareError command_joint_targets(const JointCommand& command) override;
    HardwareError command_gripper(const GripperCommand& command) override;

private:
    CapabilitySet capabilities_;
    std::string coordinate_frame_;
    JointState joint_state_;
    GripperState gripper_state_;
};

}  // namespace asteroid::hardware
