#pragma once

#include "asteroid/hardware/capabilities.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace asteroid::safety {

struct JointLimit {
    std::string joint_name;
    double minimum_position_rad;
    double maximum_position_rad;
    double maximum_velocity_rad_per_sec;
    double maximum_acceleration_rad_per_sec2;
};

struct GripperLimit {
    double minimum_opening_meters;
    double maximum_opening_meters;
    double maximum_velocity_meters_per_sec;
    double maximum_acceleration_meters_per_sec2;
};

struct SafetyPolicy {
    std::uint64_t maximum_request_age_ns;
    std::uint64_t maximum_state_age_ns;
    std::vector<JointLimit> joint_limits;
    std::optional<GripperLimit> gripper_limit;
};

struct MotionRequest {
    std::uint32_t interface_version{1};
    std::uint64_t request_id{0};
    std::uint64_t created_time_monotonic_ns{0};
    std::uint64_t trajectory_duration_ns{0};
    std::vector<std::string> joint_names;
    std::vector<double> target_position_rad;
    std::vector<double> target_velocity_rad_per_sec;
};

struct GripperRequest {
    std::uint32_t interface_version{1};
    std::uint64_t request_id{0};
    std::uint64_t created_time_monotonic_ns{0};
    std::uint64_t trajectory_duration_ns{0};
    double target_opening_meters{0.0};
};

struct SafetyContext {
    std::uint64_t now_monotonic_ns{0};
    bool motion_request_authorized{false};
    bool emergency_stop_active{false};
    bool robot_enabled{false};
};

enum class RejectionCode {
    none,
    invalid_policy,
    unauthorized,
    emergency_stop,
    robot_not_enabled,
    stale_request,
    stale_state,
    invalid_request,
    incompatible_joints,
    position_limit,
    velocity_limit,
    acceleration_limit,
    gripper_position_limit,
    gripper_velocity_limit,
    gripper_acceleration_limit,
};

struct Rejection {
    RejectionCode code{RejectionCode::none};
    std::string detail;

    explicit operator bool() const { return code != RejectionCode::none; }
};

Rejection validate_policy(const SafetyPolicy& policy);
Rejection validate_motion_request(const SafetyPolicy& policy,
                                  const asteroid::hardware::JointState& current_state,
                                  const MotionRequest& request,
                                  const SafetyContext& context);
Rejection validate_gripper_request(const SafetyPolicy& policy,
                                   const asteroid::hardware::GripperState& current_state,
                                   const GripperRequest& request,
                                   const SafetyContext& context);

}  // namespace asteroid::safety
