#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace asteroid::hardware {

constexpr std::uint32_t kCapabilitySchemaVersion = 1;

constexpr char kManipulatorCapability[] = "manipulator";
constexpr char kGripperCapability[] = "gripper";
constexpr char kGripperCommandCapability[] = "gripper.command";
constexpr char kJointStateCapability[] = "joint_state_feedback";
constexpr char kMotionRequestCapability[] = "motion.request";
constexpr char kCameraFrameCapability[] = "camera.frame";

struct CameraFrame {
    std::uint32_t interface_version{1};
    std::uint64_t sample_time_monotonic_ns{0};
    std::string camera_id;
    std::string media_type;
    std::vector<std::uint8_t> data;
};

struct Capability {
    std::string id;
    std::uint32_t interface_version;
};

struct CapabilityRequirement {
    std::string id;
    std::uint32_t interface_version;
};

struct CapabilitySet {
    std::uint32_t schema_version{kCapabilitySchemaVersion};
    std::vector<Capability> provided;

    bool supports(const CapabilityRequirement& requirement) const;
};

struct JointState {
    std::uint32_t interface_version{1};
    std::uint64_t sample_time_monotonic_ns{0};
    std::string coordinate_frame;
    std::vector<std::string> joint_names;
    std::vector<double> position_rad;
    std::vector<double> velocity_rad_per_sec;
};

struct GripperState {
    std::uint32_t interface_version{1};
    std::uint64_t sample_time_monotonic_ns{0};
    double opening_meters{0.0};
    double effort_newtons{0.0};
};

struct JointCommand {
    std::uint32_t interface_version{1};
    std::uint64_t trajectory_duration_ns{0};
    std::vector<std::string> joint_names;
    std::vector<double> target_position_rad;
    std::vector<double> target_velocity_rad_per_sec;
};

struct GripperCommand {
    std::uint32_t interface_version{1};
    std::uint64_t trajectory_duration_ns{0};
    double target_opening_meters{0.0};
};

enum class HardwareErrorCode {
    none,
    unsupported_capability,
    unavailable,
    malformed_state,
    hardware_fault,
};

struct HardwareError {
    HardwareErrorCode code{HardwareErrorCode::none};
    std::string detail;
};

bool validate_capabilities(const CapabilitySet& capabilities, HardwareError& error);
bool validate_joint_state(const JointState& state, HardwareError& error);
bool validate_gripper_state(const GripperState& state, HardwareError& error);
bool validate_gripper_command(const GripperCommand& command, HardwareError& error);

class HardwareAdapter {
public:
    virtual ~HardwareAdapter() = default;

    virtual const CapabilitySet& capabilities() const = 0;
    virtual HardwareError read_joint_state(JointState& state) = 0;
    virtual HardwareError read_gripper_state(GripperState& state) = 0;
    virtual HardwareError command_joint_targets(const JointCommand& command) = 0;
    virtual HardwareError command_gripper(const GripperCommand&) {
        return {HardwareErrorCode::unsupported_capability,
                "hardware adapter does not implement gripper commands"};
    }
    virtual HardwareError read_camera_frame(CameraFrame&) {
        return {HardwareErrorCode::unsupported_capability,
                "hardware adapter does not implement camera frames"};
    }
};

}  // namespace asteroid::hardware
