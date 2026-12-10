#include "asteroid/hardware/capabilities.hpp"
#include "asteroid/hardware/virtual_reference_adapter.hpp"

#include <cassert>
#include <limits>

namespace {

class TestAdapter final : public asteroid::hardware::HardwareAdapter {
public:
    const asteroid::hardware::CapabilitySet& capabilities() const override {
        return capabilities_;
    }

    asteroid::hardware::HardwareError read_joint_state(
        asteroid::hardware::JointState& state) override {
        state = {1, 100, "base", {"shoulder", "elbow"}, {0.2, -0.4}, {0.0, 0.1}};
        return {};
    }

    asteroid::hardware::HardwareError read_gripper_state(
        asteroid::hardware::GripperState& state) override {
        state = {1, 100, 0.04, 2.0};
        return {};
    }

    asteroid::hardware::HardwareError command_joint_targets(
        const asteroid::hardware::JointCommand&) override {
        return {asteroid::hardware::HardwareErrorCode::unsupported_capability,
                "test adapter is read-only"};
    }

private:
    asteroid::hardware::CapabilitySet capabilities_{
        asteroid::hardware::kCapabilitySchemaVersion,
        {{asteroid::hardware::kManipulatorCapability, 1},
         {asteroid::hardware::kJointStateCapability, 1},
         {asteroid::hardware::kGripperCapability, 1}},
    };
};

}  // namespace

int main() {
    using namespace asteroid::hardware;

    TestAdapter adapter;
    HardwareError error{};
    assert(validate_capabilities(adapter.capabilities(), error));
    assert(adapter.capabilities().supports({kManipulatorCapability, 1}));
    assert(!adapter.capabilities().supports({kManipulatorCapability, 2}));
    assert(!adapter.capabilities().supports({"vision.read", 1}));

    VirtualReferenceAdapter virtual_reference({"shoulder"}, {}, "base");
    assert(!virtual_reference.capabilities().supports({kCameraFrameCapability, 1}));
    VirtualReferenceAdapter camera_reference({"shoulder"}, {}, "base", true);
    assert(camera_reference.capabilities().supports({kCameraFrameCapability, 1}));

    JointState joints{};
    assert(adapter.read_joint_state(joints).code == HardwareErrorCode::none);
    assert(validate_joint_state(joints, error));
    assert(joints.joint_names[0] == "shoulder");
    assert(joints.position_rad[0] == 0.2);

    JointState mismatched_arrays = joints;
    mismatched_arrays.velocity_rad_per_sec.pop_back();
    assert(!validate_joint_state(mismatched_arrays, error));
    assert(error.code == HardwareErrorCode::malformed_state);

    JointState non_finite = joints;
    non_finite.position_rad[0] = std::numeric_limits<double>::infinity();
    assert(!validate_joint_state(non_finite, error));

    GripperState gripper{};
    assert(adapter.read_gripper_state(gripper).code == HardwareErrorCode::none);
    assert(validate_gripper_state(gripper, error));
    gripper.opening_meters = -0.01;
    assert(!validate_gripper_state(gripper, error));
    return 0;
}
