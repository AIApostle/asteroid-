#pragma once

#include <string>
#include <string_view>
#include <cstdint>
#include <vector>

namespace asteroid::json {

// Validates one bounded JSON object, rejecting duplicate keys and actuator-level
// fields before untrusted task data crosses a QNX service boundary.
bool validate_goal_arguments(std::string_view input, std::string& error);

// Reads the versioned backend selector from a robot profile. The complete
// document is parsed and duplicate object keys are rejected.
struct RobotProfileContract {
    struct Capability {
        std::string id;
        std::uint32_t interface_version{0};
    };

    std::string robot_id;
    std::string adapter_id;
    std::uint32_t adapter_interface_version{0};
    std::vector<std::string> controlled_joints;
    std::vector<std::string> gripper_joints;
    std::vector<Capability> capabilities;
};

bool read_robot_profile(std::string_view input, RobotProfileContract& profile,
                        std::string& error);

}  // namespace asteroid::json
