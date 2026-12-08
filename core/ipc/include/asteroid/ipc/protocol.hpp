#pragma once

#include <cstdint>

namespace asteroid::ipc {

// Version 2 expands the local envelope for named whole-body humanoid commands.
constexpr std::uint32_t kProtocolVersion = 2;
constexpr std::uint32_t kPayloadCapacity = 1024;
constexpr char kServiceName[] = "asteroid-ipc";
constexpr char kHardwareServiceName[] = "asteroid-hardware";
constexpr char kSafetyServiceName[] = "asteroid-safety";
constexpr char kSkillManagerServiceName[] = "asteroid-skill-manager";

enum class Operation : std::uint32_t {
    ping = 1,
    shutdown = 2,
    health = 3,
    discover_capabilities = 10,
    read_joint_state = 11,
    read_gripper_state = 12,
    validate_motion = 13,
    command_joint_targets = 14,
    skill_install = 20,
    skill_remove = 21,
    skill_list = 22,
    skill_start = 23,
    skill_stop = 24,
    skill_status = 25,
    skill_goal_dispatch = 26,
    skill_goal_status = 27,
    skill_execute_goal = 28,
    skill_query_goal = 29,
    skill_goal_catalog = 30,
    skill_goal_dispatch_json = 31,
    skill_execute_goal_json = 32,
    action_execute_json = 40,
    action_query = 41,
    command_gripper = 15,
    validate_gripper = 16,
};

enum class Status : std::uint32_t {
    ok = 0,
    invalid_message = 1,
    unsupported_version = 2,
    unsupported_operation = 3,
    service_unavailable = 4,
    unauthorized = 5,
};

struct Request {
    std::uint32_t protocol_version;
    std::uint32_t operation;
    std::uint32_t payload_size;
    std::uint32_t request_id;
    char payload[kPayloadCapacity];
};

struct Response {
    std::uint32_t protocol_version;
    std::uint32_t status;
    std::uint32_t payload_size;
    std::uint32_t request_id;
    std::uint32_t service_pid;
    char payload[kPayloadCapacity];
};

static_assert(sizeof(Request) == 1040, "QNX IPC request layout changed");
static_assert(sizeof(Response) == 1044, "QNX IPC response layout changed");

}  // namespace asteroid::ipc
