#include "asteroid/safety/motion_validator.hpp"

#include <cmath>
#include <unordered_set>

namespace asteroid::safety {
namespace {

Rejection reject(RejectionCode code, const char* detail) {
    return {code, detail};
}

bool finite_positive(double value) {
    return std::isfinite(value) && value > 0.0;
}

}  // namespace

Rejection validate_policy(const SafetyPolicy& policy) {
    if (policy.maximum_request_age_ns == 0 || policy.maximum_state_age_ns == 0 ||
        policy.joint_limits.empty()) {
        return reject(RejectionCode::invalid_policy, "safety policy is incomplete");
    }

    std::unordered_set<std::string> joint_names;
    for (const JointLimit& limit : policy.joint_limits) {
        if (limit.joint_name.empty() || !joint_names.insert(limit.joint_name).second ||
            !std::isfinite(limit.minimum_position_rad) ||
            !std::isfinite(limit.maximum_position_rad) ||
            limit.minimum_position_rad >= limit.maximum_position_rad ||
            !finite_positive(limit.maximum_velocity_rad_per_sec) ||
            !finite_positive(limit.maximum_acceleration_rad_per_sec2)) {
            return reject(RejectionCode::invalid_policy, "joint limit configuration is invalid");
        }
    }
    if (policy.gripper_limit) {
        const GripperLimit& limit = *policy.gripper_limit;
        if (!std::isfinite(limit.minimum_opening_meters) ||
            !std::isfinite(limit.maximum_opening_meters) ||
            limit.minimum_opening_meters < 0.0 ||
            limit.minimum_opening_meters >= limit.maximum_opening_meters ||
            !finite_positive(limit.maximum_velocity_meters_per_sec) ||
            !finite_positive(limit.maximum_acceleration_meters_per_sec2)) {
            return reject(RejectionCode::invalid_policy,
                          "gripper limit configuration is invalid");
        }
    }
    return {};
}

Rejection validate_motion_request(const SafetyPolicy& policy,
                                  const asteroid::hardware::JointState& current_state,
                                  const MotionRequest& request,
                                  const SafetyContext& context) {
    const Rejection policy_error = validate_policy(policy);
    if (policy_error) {
        return policy_error;
    }
    if (!context.motion_request_authorized) {
        return reject(RejectionCode::unauthorized, "motion.request permission is required");
    }
    if (context.emergency_stop_active) {
        return reject(RejectionCode::emergency_stop, "emergency stop is active");
    }
    if (!context.robot_enabled) {
        return reject(RejectionCode::robot_not_enabled, "robot is not in an enabled state");
    }

    if (context.now_monotonic_ns == 0 || request.request_id == 0 ||
        request.interface_version != 1 || request.trajectory_duration_ns == 0 ||
        request.trajectory_duration_ns < 1'000'000ULL ||
        request.trajectory_duration_ns > 60'000'000'000ULL ||
        request.created_time_monotonic_ns == 0 ||
        request.created_time_monotonic_ns > context.now_monotonic_ns) {
        return reject(RejectionCode::invalid_request, "motion request metadata is invalid");
    }
    if (context.now_monotonic_ns - request.created_time_monotonic_ns >
        policy.maximum_request_age_ns) {
        return reject(RejectionCode::stale_request, "motion request has expired");
    }

    asteroid::hardware::HardwareError state_error{};
    if (!asteroid::hardware::validate_joint_state(current_state, state_error)) {
        return reject(RejectionCode::invalid_request, "current joint feedback is malformed");
    }
    if (current_state.sample_time_monotonic_ns > context.now_monotonic_ns ||
        context.now_monotonic_ns - current_state.sample_time_monotonic_ns >
            policy.maximum_state_age_ns) {
        return reject(RejectionCode::stale_state, "joint feedback is stale");
    }

    const std::size_t joint_count = current_state.joint_names.size();
    if (joint_count != policy.joint_limits.size() ||
        joint_count != request.joint_names.size() ||
        joint_count != request.target_position_rad.size() ||
        joint_count != request.target_velocity_rad_per_sec.size()) {
        return reject(RejectionCode::incompatible_joints,
                      "request, policy, and feedback joint counts differ");
    }

    const double duration_seconds = static_cast<double>(request.trajectory_duration_ns) / 1.0e9;
    for (std::size_t index = 0; index < joint_count; ++index) {
        const JointLimit& limit = policy.joint_limits[index];
        const double target_position = request.target_position_rad[index];
        const double target_velocity = request.target_velocity_rad_per_sec[index];
        if (current_state.joint_names[index] != limit.joint_name ||
            request.joint_names[index] != limit.joint_name) {
            return reject(RejectionCode::incompatible_joints,
                          "joint ordering does not match the configured robot profile");
        }
        if (current_state.position_rad[index] < limit.minimum_position_rad ||
            current_state.position_rad[index] > limit.maximum_position_rad) {
            return reject(RejectionCode::position_limit,
                          "measured joint position is outside the configured limits");
        }
        if (std::abs(current_state.velocity_rad_per_sec[index]) >
            limit.maximum_velocity_rad_per_sec) {
            return reject(RejectionCode::velocity_limit,
                          "measured joint velocity exceeds the configured limit");
        }
        if (!std::isfinite(target_position) || !std::isfinite(target_velocity)) {
            return reject(RejectionCode::invalid_request, "motion values must be finite");
        }
        if (target_position < limit.minimum_position_rad ||
            target_position > limit.maximum_position_rad) {
            return reject(RejectionCode::position_limit, "target position exceeds a joint limit");
        }
        const double average_velocity =
            std::abs(target_position - current_state.position_rad[index]) / duration_seconds;
        if (std::abs(target_velocity) > limit.maximum_velocity_rad_per_sec ||
            average_velocity > limit.maximum_velocity_rad_per_sec) {
            return reject(RejectionCode::velocity_limit, "requested motion exceeds a velocity limit");
        }
        const double acceleration =
            std::abs(target_velocity - current_state.velocity_rad_per_sec[index]) / duration_seconds;
        if (acceleration > limit.maximum_acceleration_rad_per_sec2) {
            return reject(RejectionCode::acceleration_limit,
                          "requested motion exceeds an acceleration limit");
        }
    }
    return {};
}

Rejection validate_gripper_request(const SafetyPolicy& policy,
                                   const asteroid::hardware::GripperState& current_state,
                                   const GripperRequest& request,
                                   const SafetyContext& context) {
    const Rejection policy_error = validate_policy(policy);
    if (policy_error) return policy_error;
    if (!policy.gripper_limit) {
        return reject(RejectionCode::invalid_policy,
                      "safety policy has no gripper limits");
    }
    if (!context.motion_request_authorized) {
        return reject(RejectionCode::unauthorized, "motion.request permission is required");
    }
    if (context.emergency_stop_active) {
        return reject(RejectionCode::emergency_stop, "emergency stop is active");
    }
    if (!context.robot_enabled) {
        return reject(RejectionCode::robot_not_enabled, "robot is not in an enabled state");
    }
    if (context.now_monotonic_ns == 0 || request.request_id == 0 ||
        request.interface_version != 1 || request.trajectory_duration_ns < 1'000'000ULL ||
        request.trajectory_duration_ns > 60'000'000'000ULL ||
        request.created_time_monotonic_ns == 0 ||
        request.created_time_monotonic_ns > context.now_monotonic_ns ||
        !std::isfinite(request.target_opening_meters)) {
        return reject(RejectionCode::invalid_request,
                      "gripper request metadata or target is invalid");
    }
    if (context.now_monotonic_ns - request.created_time_monotonic_ns >
        policy.maximum_request_age_ns) {
        return reject(RejectionCode::stale_request, "gripper request has expired");
    }
    asteroid::hardware::HardwareError state_error{};
    if (!asteroid::hardware::validate_gripper_state(current_state, state_error)) {
        return reject(RejectionCode::invalid_request,
                      "current gripper feedback is malformed");
    }
    if (current_state.sample_time_monotonic_ns > context.now_monotonic_ns ||
        context.now_monotonic_ns - current_state.sample_time_monotonic_ns >
            policy.maximum_state_age_ns) {
        return reject(RejectionCode::stale_state, "gripper feedback is stale");
    }

    const GripperLimit& limit = *policy.gripper_limit;
    if (current_state.opening_meters < limit.minimum_opening_meters ||
        current_state.opening_meters > limit.maximum_opening_meters ||
        request.target_opening_meters < limit.minimum_opening_meters ||
        request.target_opening_meters > limit.maximum_opening_meters) {
        return reject(RejectionCode::gripper_position_limit,
                      "measured or target gripper opening exceeds configured limits");
    }
    const double duration_seconds =
        static_cast<double>(request.trajectory_duration_ns) / 1.0e9;
    const double distance =
        std::abs(request.target_opening_meters - current_state.opening_meters);
    const double peak_velocity = 1.5 * distance / duration_seconds;
    if (peak_velocity > limit.maximum_velocity_meters_per_sec) {
        return reject(RejectionCode::gripper_velocity_limit,
                      "gripper trajectory exceeds the configured velocity limit");
    }
    const double peak_acceleration =
        6.0 * distance / (duration_seconds * duration_seconds);
    if (peak_acceleration > limit.maximum_acceleration_meters_per_sec2) {
        return reject(RejectionCode::gripper_acceleration_limit,
                      "gripper trajectory exceeds the configured acceleration limit");
    }
    return {};
}

}  // namespace asteroid::safety
