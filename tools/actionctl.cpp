#include "asteroid/ipc/protocol.hpp"
#include "asteroid/ipc/qnx_client.hpp"
#include "asteroid/json.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct ActionDefinition {
    const char* id;
    const char* description;
    const char* service_name;
    std::array<const char*, 2> required_capabilities;
    std::array<const char*, 2> required_joints;
    const char* arguments_schema;
};

constexpr std::array<ActionDefinition, 2> kActions{{
    {
        "humanoid.wave",
        "Raise the left arm slowly and return it to its measured starting pose.",
        "asteroid-action-wave",
        {"joint_state_feedback@1", "motion.request@1"},
        {"left_shoulder_pitch", "left_elbow"},
        R"({"type":"object","properties":{"repetitions":{"type":"integer","minimum":1,"maximum":3}},"required":["repetitions"],"additionalProperties":false})",
    },
    {
        "humanoid.gripper.set_opening",
        "Move a supported gripper to a bounded opening and verify feedback.",
        "asteroid-action-gripper",
        {"gripper@1", "gripper.command@1"},
        {"", ""},
        R"({"type":"object","properties":{"opening_meters":{"type":"number","minimum":0.044,"maximum":0.09},"duration_ms":{"type":"integer","minimum":100,"maximum":60000}},"required":["opening_meters","duration_ms"],"additionalProperties":false})",
    },
}};

bool valid_token(std::string_view value, std::size_t maximum) {
    return !value.empty() && value.size() <= maximum &&
        ((value.front() >= 'a' && value.front() <= 'z') ||
         (value.front() >= '0' && value.front() <= '9')) &&
        std::all_of(value.begin(), value.end(), [](char character) {
            return (character >= 'a' && character <= 'z') ||
                   (character >= '0' && character <= '9') ||
                   character == '.' || character == '_' || character == '-';
        });
}

bool has_capability(const asteroid::json::RobotProfileContract& profile,
                    std::string_view capability) {
    const auto separator = capability.rfind('@');
    if (separator == std::string_view::npos) return false;
    const std::string id(capability.substr(0, separator));
    const std::string version_text(capability.substr(separator + 1));
    if (version_text.size() != 1 || version_text[0] < '1' || version_text[0] > '9') {
        return false;
    }
    const auto version = static_cast<std::uint32_t>(version_text[0] - '0');
    return std::any_of(profile.capabilities.begin(), profile.capabilities.end(),
        [&](const auto& entry) {
            return entry.id == id && entry.interface_version == version;
        });
}

bool has_joint(const asteroid::json::RobotProfileContract& profile,
               std::string_view joint) {
    return std::find(profile.controlled_joints.begin(), profile.controlled_joints.end(),
                     joint) != profile.controlled_joints.end();
}

bool profile_supports(const ActionDefinition& action,
                      const asteroid::json::RobotProfileContract& profile) {
    const bool reference_backend =
        (profile.robot_id == "unitree.h1.reference" &&
         profile.adapter_id == "mujoco.tcp") ||
        (profile.robot_id == "asteroid.humanoid.reference" &&
         profile.adapter_id == "asteroid.virtual.reference");
    if (!reference_backend) return false;
    for (const char* capability : action.required_capabilities) {
        if (capability[0] != '\0' && !has_capability(profile, capability)) return false;
    }
    for (const char* joint : action.required_joints) {
        if (joint[0] != '\0' && !has_joint(profile, joint)) return false;
    }
    if (std::string_view(action.id) == "humanoid.gripper.set_opening" &&
        profile.gripper_joints.empty()) return false;
    return true;
}

bool read_profile(const char* path, asteroid::json::RobotProfileContract& profile,
                  std::string& error) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "could not open robot profile";
        return false;
    }
    input.seekg(0, std::ios::end);
    const std::streamoff size = input.tellg();
    if (size <= 0 || size > 1024 * 1024) {
        error = "robot profile must be between 1 byte and 1 MiB";
        return false;
    }
    input.seekg(0, std::ios::beg);
    std::string contents(static_cast<std::size_t>(size), '\0');
    if (!input.read(contents.data(), static_cast<std::streamsize>(size))) {
        error = "could not read robot profile";
        return false;
    }
    return asteroid::json::read_robot_profile(contents, profile, error);
}

void print_catalog(const asteroid::json::RobotProfileContract& profile) {
    std::cout << "{\"schema_version\":1,\"robot_profile_id\":\""
              << profile.robot_id << "\",\"actions\":[";
    bool first = true;
    for (const auto& action : kActions) {
        if (!profile_supports(action, profile) ||
            !asteroid::ipc::service_available(action.service_name)) continue;
        if (!first) std::cout << ',';
        first = false;
        std::cout << "{\"id\":\"" << action.id << "\",\"description\":\""
                  << action.description << "\",\"required_capabilities\":[\""
                  << action.required_capabilities[0] << "\",\""
                  << action.required_capabilities[1] << "\"],\"arguments_schema\":"
                  << action.arguments_schema << '}';
    }
    std::cout << "]}\n";
}

const ActionDefinition* find_action(std::string_view id) {
    const auto found = std::find_if(kActions.begin(), kActions.end(),
        [id](const auto& action) { return id == action.id; });
    return found == kActions.end() ? nullptr : &*found;
}

int send_action_request(const ActionDefinition& action,
                        asteroid::ipc::Operation operation,
                        std::string_view payload) {
    asteroid::ipc::Response response{};
    if (!asteroid::ipc::send_request(operation, payload, response, action.service_name)) {
        return 1;
    }
    std::cout.write(response.payload, response.payload_size);
    std::cout << '\n';
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 2 && std::string_view(argv[1]) == "catalog") {
        if (argc > 3) {
            std::cerr << "usage: asteroid_actionctl catalog [robot_profile.json]\n";
            return 2;
        }
        const char* path = argc == 3 ? argv[2] : "/etc/asteroid/robot_profile.json";
        asteroid::json::RobotProfileContract profile{};
        std::string error;
        if (!read_profile(path, profile, error)) {
            std::cerr << "asteroid_actionctl: " << error << '\n';
            return 1;
        }
        print_catalog(profile);
        return 0;
    }
    if (argc == 5 && std::string_view(argv[1]) == "execute") {
        const ActionDefinition* action = find_action(argv[2]);
        const std::string_view goal_id(argv[3]);
        const std::string_view arguments(argv[4]);
        if (action == nullptr || !valid_token(goal_id, 48) || arguments.empty() ||
            arguments.size() >= asteroid::ipc::kPayloadCapacity - goal_id.size() - 1) {
            std::cerr << "asteroid_actionctl: invalid action, goal ID, or argument payload\n";
            return 2;
        }
        const std::string payload = std::string(goal_id) + "|" + std::string(arguments);
        return send_action_request(*action, asteroid::ipc::Operation::action_execute_json,
                                   payload);
    }
    if (argc == 4 && std::string_view(argv[1]) == "status") {
        const ActionDefinition* action = find_action(argv[2]);
        const std::string_view goal_id(argv[3]);
        if (action == nullptr || !valid_token(goal_id, 48)) {
            std::cerr << "asteroid_actionctl: invalid action or goal ID\n";
            return 2;
        }
        return send_action_request(*action, asteroid::ipc::Operation::action_query, goal_id);
    }
    std::cerr << "usage: asteroid_actionctl <catalog [profile]|execute <action-id> "
                 "<goal-id> <arguments-json>|status <action-id> <goal-id>>\n";
    return 2;
}
