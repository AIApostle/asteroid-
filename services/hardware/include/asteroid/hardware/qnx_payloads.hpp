#pragma once

#include <cstddef>
#include <cstdint>

namespace asteroid::hardware::qnx {

constexpr std::size_t kIdentifierBytes = 32;
constexpr std::size_t kMaximumCapabilities = 8;
constexpr std::size_t kMaximumJoints = 20;

struct JointTarget {
    char name[kIdentifierBytes];
    double position_rad;
    double velocity_rad_per_sec;
};

struct JointCommandPayload {
    std::uint32_t interface_version;
    std::uint32_t count;
    std::uint64_t trajectory_duration_ns;
    JointTarget joints[kMaximumJoints];
};

struct CapabilityEntry {
    char id[kIdentifierBytes];
    std::uint32_t interface_version;
};

struct CapabilityList {
    std::uint32_t schema_version;
    std::uint32_t count;
    CapabilityEntry entries[kMaximumCapabilities];
};

struct JointRecord {
    char name[kIdentifierBytes];
    double position_rad;
    double velocity_rad_per_sec;
};

struct JointStatePayload {
    std::uint32_t interface_version;
    std::uint32_t reserved;
    std::uint64_t sample_time_monotonic_ns;
    std::uint32_t count;
    char coordinate_frame[kIdentifierBytes];
    std::uint32_t records_alignment;
    JointRecord joints[kMaximumJoints];
};

struct GripperStatePayload {
    std::uint32_t interface_version;
    std::uint32_t reserved;
    std::uint64_t sample_time_monotonic_ns;
    double opening_meters;
    double effort_newtons;
};

struct GripperCommandPayload {
    std::uint32_t interface_version;
    std::uint32_t reserved;
    std::uint64_t trajectory_duration_ns;
    double target_opening_meters;
};

static_assert(sizeof(CapabilityEntry) == 36, "capability IPC payload layout changed");
static_assert(sizeof(CapabilityList) == 296, "capability list IPC payload layout changed");
static_assert(sizeof(JointRecord) == 48, "joint IPC payload layout changed");
static_assert(offsetof(JointStatePayload, joints) == 56, "joint state IPC payload layout changed");
static_assert(sizeof(JointStatePayload) == 1016, "joint state IPC payload layout changed");
static_assert(sizeof(GripperStatePayload) == 32, "gripper IPC payload layout changed");
static_assert(sizeof(GripperCommandPayload) == 24, "gripper command payload layout changed");
static_assert(sizeof(JointTarget) == 48, "joint target layout changed");
static_assert(sizeof(JointCommandPayload) == 976, "joint command layout changed");

}  // namespace asteroid::hardware::qnx
