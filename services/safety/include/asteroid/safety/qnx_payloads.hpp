#pragma once

#include <cstddef>
#include <cstdint>

namespace asteroid::safety::qnx {

constexpr std::size_t kMaximumJoints = 20;
constexpr std::size_t kIdentifierBytes = 32;
constexpr std::size_t kDetailBytes = 192;

struct MotionJointTarget {
    char name[kIdentifierBytes];
    double target_position_rad;
    double target_velocity_rad_per_sec;
};

struct MotionRequestPayload {
    std::uint32_t interface_version;
    std::uint32_t joint_count;
    std::uint64_t request_id;
    std::uint64_t created_time_monotonic_ns;
    std::uint64_t trajectory_duration_ns;
    MotionJointTarget joints[kMaximumJoints];
};

struct GripperRequestPayload {
    std::uint32_t interface_version;
    std::uint32_t reserved;
    std::uint64_t request_id;
    std::uint64_t created_time_monotonic_ns;
    std::uint64_t trajectory_duration_ns;
    double target_opening_meters;
};

struct ValidationResultPayload {
    std::uint32_t rejection_code;
    char detail[kDetailBytes];
};

static_assert(sizeof(MotionJointTarget) == 48, "motion target layout changed");
static_assert(sizeof(MotionRequestPayload) == 992, "motion request layout changed");
static_assert(sizeof(GripperRequestPayload) == 40, "gripper request layout changed");
static_assert(sizeof(ValidationResultPayload) == 196, "validation result layout changed");
static_assert(sizeof(MotionRequestPayload) <= 1024, "motion request exceeds IPC envelope");

}  // namespace asteroid::safety::qnx
