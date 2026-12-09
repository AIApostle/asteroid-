#include "asteroid/json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <set>
#include <utility>

namespace asteroid::json {
namespace {

class Parser {
public:
    explicit Parser(std::string_view input) : input_(input) {}

    bool parse_object(std::string& error) {
        skip_space();
        if (!parse_value(0, true)) {
            error = error_;
            return false;
        }
        skip_space();
        if (position_ != input_.size()) {
            error = "JSON contains trailing data";
            return false;
        }
        return true;
    }

    bool parse_robot_profile(RobotProfileContract& profile, std::string& error) {
        reject_actuator_fields_ = false;
        skip_space();
        if (position_ >= input_.size() || input_[position_++] != '{') {
            error = "robot profile must be a JSON object";
            return false;
        }
        bool found_adapter = false;
        bool found_schema = false;
        bool found_robot_id = false;
        bool found_controlled_joints = false;
        bool found_capabilities = false;
        std::set<std::string> root_keys;
        skip_space();
        while (position_ < input_.size() && input_[position_] != '}') {
            std::string key;
            if (!parse_string(&key) || !root_keys.insert(key).second) {
                error = error_.empty() ? "robot profile contains a duplicate key" : error_;
                return false;
            }
            skip_space();
            if (position_ >= input_.size() || input_[position_++] != ':') {
                error = "robot profile is missing ':'";
                return false;
            }
            skip_space();
            if (key == "schema_version") {
                std::uint32_t version = 0;
                if (!parse_positive_integer(version) || version != 1) {
                    error = "robot profile schema_version must be 1";
                    return false;
                }
                found_schema = true;
            } else if (key == "robot_id") {
                if (position_ >= input_.size() || input_[position_] != '"' ||
                    !parse_string(&profile.robot_id)) {
                    error = "robot profile robot_id must be a string";
                    return false;
                }
                found_robot_id = true;
            } else if (key == "hardware_adapter") {
                if (!parse_adapter_object(profile.adapter_id,
                                          profile.adapter_interface_version)) {
                    error = error_.empty() ? "robot profile hardware_adapter is invalid" : error_;
                    return false;
                }
                found_adapter = true;
            } else if (key == "controlled_joints") {
                if (!parse_string_array(profile.controlled_joints, 20)) {
                    error = error_.empty() ? "robot profile controlled_joints is invalid" : error_;
                    return false;
                }
                found_controlled_joints = true;
            } else if (key == "gripper_joints") {
                if (!parse_string_array(profile.gripper_joints, 2)) {
                    error = error_.empty() ? "robot profile gripper_joints is invalid" : error_;
                    return false;
                }
            } else if (key == "capabilities") {
                if (!parse_capability_array(profile.capabilities)) {
                    error = error_.empty() ? "robot profile capabilities are invalid" : error_;
                    return false;
                }
                found_capabilities = true;
            } else if (key == "motion_actions") {
                if (!parse_motion_action_array(profile.motion_actions)) {
                    error = error_.empty() ? "robot profile motion_actions are invalid" : error_;
                    return false;
                }
            } else if (!parse_value(1)) {
                error = error_;
                return false;
            }
            skip_space();
            if (position_ < input_.size() && input_[position_] == ',') {
                ++position_;
                skip_space();
                if (position_ < input_.size() && input_[position_] == '}') {
                    error = "robot profile object has a trailing comma";
                    return false;
                }
                continue;
            }
            break;
        }
        if (position_ >= input_.size() || input_[position_++] != '}') {
            error = "robot profile object is incomplete";
            return false;
        }
        skip_space();
        if (position_ != input_.size()) {
            error = "robot profile contains trailing data";
            return false;
        }
        if (!found_schema || !found_robot_id || profile.robot_id.empty() || !found_adapter ||
            profile.adapter_id.empty() || profile.adapter_interface_version == 0 ||
            !found_controlled_joints || !found_capabilities || profile.controlled_joints.empty() ||
            profile.controlled_joints.size() > 20 || profile.gripper_joints.size() > 2 ||
            (profile.gripper_joints.size() != 0 && profile.gripper_joints.size() != 2)) {
            error = "robot profile needs identity, adapter, and controlled joint declarations";
            return false;
        }
        if (!profile.motion_actions.empty() &&
            profile.adapter_id != "mujoco.tcp" &&
            profile.adapter_id != "asteroid.virtual.reference") {
            error = "profile-defined motion actions are simulation-only";
            return false;
        }
        std::set<std::string> joint_names(profile.controlled_joints.begin(),
                                           profile.controlled_joints.end());
        if (joint_names.size() != profile.controlled_joints.size()) {
            error = "robot profile repeats a controlled joint";
            return false;
        }
        for (const auto& name : profile.gripper_joints) {
            if (name.empty() || !joint_names.insert(name).second) {
                error = "robot profile has an empty or repeated gripper joint";
                return false;
            }
        }
        std::set<std::string> action_ids;
        for (const auto& action : profile.motion_actions) {
            if (!action_ids.insert(action.id).second ||
                action.id == "humanoid.wave" ||
                action.id == "humanoid.gripper.set_opening") {
                error = "robot profile repeats or overrides a built-in action ID";
                return false;
            }
            for (const auto& joint_offset : action.joint_offsets) {
                if (std::find(profile.controlled_joints.begin(),
                              profile.controlled_joints.end(),
                              joint_offset.joint_name) == profile.controlled_joints.end()) {
                    error = "robot profile motion action names an uncontrolled joint";
                    return false;
                }
            }
        }
        bool has_gripper = false;
        bool has_gripper_command = false;
        bool has_joint_state_feedback = false;
        bool has_motion_request = false;
        for (const auto& capability : profile.capabilities) {
            if (capability.id == "gripper" && capability.interface_version == 1) has_gripper = true;
            if (capability.id == "gripper.command" && capability.interface_version == 1)
                has_gripper_command = true;
            if (capability.id == "joint_state_feedback" &&
                capability.interface_version == 1) has_joint_state_feedback = true;
            if (capability.id == "motion.request" &&
                capability.interface_version == 1) has_motion_request = true;
        }
        if (has_gripper != !profile.gripper_joints.empty() ||
            (has_gripper_command && !has_gripper)) {
            error = "robot profile gripper joints and capabilities are inconsistent";
            return false;
        }
        if (!profile.motion_actions.empty() &&
            (!has_joint_state_feedback || !has_motion_request)) {
            error = "profile-defined motion actions require joint_state_feedback@1 and motion.request@1";
            return false;
        }
        return true;
    }

private:
    bool fail(const char* message) {
        if (error_.empty()) error_ = message;
        return false;
    }

    void skip_space() {
        while (position_ < input_.size() && (input_[position_] == ' ' || input_[position_] == '\t' ||
               input_[position_] == '\r' || input_[position_] == '\n')) ++position_;
    }

    bool parse_value(unsigned depth, bool require_object = false) {
        if (depth > 16) return fail("JSON nesting exceeds 16 levels");
        skip_space();
        if (position_ >= input_.size()) return fail("JSON value is incomplete");
        const char current = input_[position_];
        if (depth == 16 && (current == '{' || current == '['))
            return fail("JSON nesting exceeds 16 levels");
        if (current == '{') return parse_object_value(depth + 1);
        if (require_object) return fail("goal arguments must be a JSON object");
        if (current == '[') return parse_array(depth + 1);
        if (current == '"') return parse_string(nullptr);
        if (current == 't') return parse_literal("true");
        if (current == 'f') return parse_literal("false");
        if (current == 'n') return parse_literal("null");
        if (current == '-' || (current >= '0' && current <= '9')) return parse_number();
        return fail("JSON contains an invalid value");
    }

    bool parse_adapter_object(std::string& adapter_id, std::uint32_t& interface_version) {
        skip_space();
        if (position_ >= input_.size() || input_[position_++] != '{')
            return fail("hardware_adapter must be an object");
        bool found_id = false;
        bool found_version = false;
        std::set<std::string> keys;
        skip_space();
        while (position_ < input_.size() && input_[position_] != '}') {
            std::string key;
            if (!parse_string(&key)) return false;
            if (!keys.insert(key).second) return fail("hardware_adapter contains a duplicate key");
            skip_space();
            if (position_ >= input_.size() || input_[position_++] != ':')
                return fail("hardware_adapter is missing ':'");
            skip_space();
            if (key == "id") {
                if (position_ >= input_.size() || input_[position_] != '"' ||
                    !parse_string(&adapter_id)) return fail("hardware_adapter.id must be a string");
                found_id = true;
            } else if (key == "interface_version") {
                if (!parse_positive_integer(interface_version))
                    return fail("hardware_adapter.interface_version must be a positive integer");
                found_version = true;
            } else if (!parse_value(2)) {
                return false;
            }
            skip_space();
            if (position_ < input_.size() && input_[position_] == ',') {
                ++position_;
                skip_space();
                if (position_ < input_.size() && input_[position_] == '}')
                    return fail("hardware_adapter object has a trailing comma");
                continue;
            }
            break;
        }
        if (position_ >= input_.size() || input_[position_++] != '}')
            return fail("hardware_adapter object is incomplete");
        if (!found_id || !found_version) return fail("hardware_adapter id or version is missing");
        return true;
    }

    bool parse_positive_integer(std::uint32_t& value) {
        if (position_ >= input_.size() || input_[position_] < '0' || input_[position_] > '9') return false;
        if (input_[position_] == '0') return false;
        std::uint64_t parsed = 0;
        while (position_ < input_.size() && input_[position_] >= '0' && input_[position_] <= '9') {
            parsed = parsed * 10 + static_cast<unsigned>(input_[position_] - '0');
            if (parsed > UINT32_MAX) return false;
            ++position_;
        }
        if (position_ < input_.size() && (input_[position_] == '.' || input_[position_] == 'e' ||
                                           input_[position_] == 'E')) return false;
        value = static_cast<std::uint32_t>(parsed);
        return true;
    }

    bool parse_string_array(std::vector<std::string>& values, std::size_t maximum) {
        skip_space();
        if (position_ >= input_.size() || input_[position_++] != '[')
            return fail("robot profile joint field must be an array");
        skip_space();
        while (position_ < input_.size() && input_[position_] != ']') {
            if (values.size() >= maximum) return fail("robot profile joint array exceeds its limit");
            std::string value;
            if (!parse_string(&value) || value.empty())
                return fail("robot profile joint names must be non-empty strings");
            values.push_back(std::move(value));
            skip_space();
            if (position_ < input_.size() && input_[position_] == ',') {
                ++position_;
                skip_space();
                if (position_ < input_.size() && input_[position_] == ']')
                    return fail("robot profile joint array has a trailing comma");
                continue;
            }
            break;
        }
        if (position_ >= input_.size() || input_[position_++] != ']')
            return fail("robot profile joint array is incomplete");
        return true;
    }

    bool parse_motion_action_array(
        std::vector<RobotProfileContract::MotionAction>& actions) {
        skip_space();
        if (position_ >= input_.size() || input_[position_++] != '[')
            return fail("robot profile motion_actions must be an array");
        std::set<std::string> seen;
        skip_space();
        while (position_ < input_.size() && input_[position_] != ']') {
            if (actions.size() >= 16)
                return fail("robot profile has too many motion actions");
            RobotProfileContract::MotionAction action{};
            if (!parse_motion_action(action)) return false;
            if (!seen.insert(action.id).second)
                return fail("robot profile repeats a motion action ID");
            actions.push_back(std::move(action));
            skip_space();
            if (position_ < input_.size() && input_[position_] == ',') {
                ++position_;
                skip_space();
                if (position_ < input_.size() && input_[position_] == ']')
                    return fail("robot profile motion_actions has a trailing comma");
                continue;
            }
            break;
        }
        if (position_ >= input_.size() || input_[position_++] != ']')
            return fail("robot profile motion_actions is incomplete");
        return true;
    }

    bool parse_motion_action(RobotProfileContract::MotionAction& action) {
        skip_space();
        if (position_ >= input_.size() || input_[position_++] != '{')
            return fail("robot profile motion action must be an object");
        bool found_id = false;
        bool found_description = false;
        bool found_offsets = false;
        bool found_duration = false;
        std::set<std::string> keys;
        skip_space();
        while (position_ < input_.size() && input_[position_] != '}') {
            std::string key;
            if (!parse_string(&key) || !keys.insert(key).second)
                return fail("robot profile motion action has a duplicate key");
            skip_space();
            if (position_ >= input_.size() || input_[position_++] != ':')
                return fail("robot profile motion action is missing ':'");
            skip_space();
            if (key == "id") {
                if (position_ >= input_.size() || input_[position_] != '"' ||
                    !parse_string(&action.id))
                    return fail("motion action id must be a string");
                found_id = true;
            } else if (key == "description") {
                if (position_ >= input_.size() || input_[position_] != '"' ||
                    !parse_string(&action.description))
                    return fail("motion action description must be a string");
                found_description = true;
            } else if (key == "joint_offsets") {
                if (!parse_joint_offsets(action.joint_offsets))
                    return false;
                found_offsets = true;
            } else if (key == "duration_ms") {
                if (!parse_positive_integer(action.duration_ms))
                    return fail("motion action duration_ms must be a positive integer");
                found_duration = true;
            } else {
                return fail("robot profile motion action contains an unknown field");
            }
            skip_space();
            if (position_ < input_.size() && input_[position_] == ',') {
                ++position_;
                skip_space();
                if (position_ < input_.size() && input_[position_] == '}')
                    return fail("robot profile motion action has a trailing comma");
                continue;
            }
            break;
        }
        if (position_ >= input_.size() || input_[position_++] != '}')
            return fail("robot profile motion action is incomplete");
        if (!found_id || !found_description || !found_offsets || !found_duration ||
            !valid_motion_action_id(action.id) || action.description.empty() ||
            action.description.size() > 200 ||
            action.duration_ms < 1000 || action.duration_ms > 15000 ||
            action.joint_offsets.empty()) {
            return fail("motion action needs a valid ID, description, joints, and duration");
        }
        return true;
    }

    bool parse_joint_offsets(
        std::vector<RobotProfileContract::MotionAction::JointOffset>& offsets) {
        skip_space();
        if (position_ >= input_.size() || input_[position_++] != '[')
            return fail("motion action joint_offsets must be an array");
        std::set<std::string> seen;
        skip_space();
        while (position_ < input_.size() && input_[position_] != ']') {
            if (offsets.size() >= 4)
                return fail("motion action may move at most four joints");
            skip_space();
            if (position_ >= input_.size() || input_[position_++] != '{')
                return fail("motion action joint offset must be an object");
            RobotProfileContract::MotionAction::JointOffset offset{};
            bool found_joint = false;
            bool found_offset = false;
            std::set<std::string> keys;
            skip_space();
            while (position_ < input_.size() && input_[position_] != '}') {
                std::string key;
                if (!parse_string(&key) || !keys.insert(key).second)
                    return fail("motion action joint offset has a duplicate key");
                skip_space();
                if (position_ >= input_.size() || input_[position_++] != ':')
                    return fail("motion action joint offset is missing ':'");
                skip_space();
                if (key == "joint") {
                    if (position_ >= input_.size() || input_[position_] != '"' ||
                        !parse_string(&offset.joint_name))
                        return fail("motion action joint must be a string");
                    found_joint = true;
                } else if (key == "offset_rad") {
                    if (!parse_number(&offset.offset_rad) ||
                        !std::isfinite(offset.offset_rad) ||
                        offset.offset_rad == 0.0 ||
                        std::abs(offset.offset_rad) > 0.2) {
                        return fail("motion action offset_rad must be finite and within +/-0.2");
                    }
                    found_offset = true;
                } else if (!parse_value(5)) {
                    return false;
                }
                skip_space();
                if (position_ < input_.size() && input_[position_] == ',') {
                    ++position_;
                    skip_space();
                    if (position_ < input_.size() && input_[position_] == '}')
                        return fail("motion action joint offset has a trailing comma");
                    continue;
                }
                break;
            }
            if (position_ >= input_.size() || input_[position_++] != '}')
                return fail("motion action joint offset is incomplete");
            if (!found_joint || !found_offset || offset.joint_name.empty() ||
                offset.joint_name.size() >= 32 ||
                !seen.insert(offset.joint_name).second) {
                return fail("motion action joints must be unique, named, and bounded");
            }
            offsets.push_back(std::move(offset));
            skip_space();
            if (position_ < input_.size() && input_[position_] == ',') {
                ++position_;
                skip_space();
                if (position_ < input_.size() && input_[position_] == ']')
                    return fail("motion action joint_offsets has a trailing comma");
                continue;
            }
            break;
        }
        if (position_ >= input_.size() || input_[position_++] != ']')
            return fail("motion action joint_offsets is incomplete");
        return true;
    }

    static bool valid_motion_action_id(const std::string& id) {
        constexpr std::string_view prefix = "humanoid.";
        if (id.size() <= prefix.size() || id.size() > 64 ||
            id.compare(0, prefix.size(), prefix) != 0) return false;
        return std::all_of(id.begin(), id.end(), [](char character) {
            return (character >= 'a' && character <= 'z') ||
                   (character >= '0' && character <= '9') ||
                   character == '.' || character == '_' || character == '-';
        });
    }

    bool parse_capability_array(std::vector<RobotProfileContract::Capability>& capabilities) {
        skip_space();
        if (position_ >= input_.size() || input_[position_++] != '[')
            return fail("robot profile capabilities must be an array");
        std::set<std::string> seen;
        skip_space();
        while (position_ < input_.size() && input_[position_] != ']') {
            if (capabilities.size() >= 16) return fail("robot profile has too many capabilities");
            skip_space();
            if (position_ >= input_.size() || input_[position_++] != '{')
                return fail("robot profile capability must be an object");
            RobotProfileContract::Capability capability{};
            bool found_id = false;
            bool found_version = false;
            std::set<std::string> keys;
            skip_space();
            while (position_ < input_.size() && input_[position_] != '}') {
                std::string key;
                if (!parse_string(&key)) return false;
                if (!keys.insert(key).second) return fail("robot profile capability has a duplicate key");
                skip_space();
                if (position_ >= input_.size() || input_[position_++] != ':')
                    return fail("robot profile capability is missing ':'");
                skip_space();
                if (key == "id") {
                    if (position_ >= input_.size() || input_[position_] != '"' ||
                        !parse_string(&capability.id)) return fail("capability id must be a string");
                    found_id = true;
                } else if (key == "interface_version") {
                    if (!parse_positive_integer(capability.interface_version))
                        return fail("capability interface_version must be a positive integer");
                    found_version = true;
                } else if (!parse_value(3)) {
                    return false;
                }
                skip_space();
                if (position_ < input_.size() && input_[position_] == ',') {
                    ++position_;
                    skip_space();
                    if (position_ < input_.size() && input_[position_] == '}')
                        return fail("robot profile capability has a trailing comma");
                    continue;
                }
                break;
            }
            if (position_ >= input_.size() || input_[position_++] != '}')
                return fail("robot profile capability object is incomplete");
            if (!found_id || !found_version || !valid_capability_id(capability.id))
                return fail("robot profile capability needs id and positive version");
            if (!seen.insert(capability.id).second)
                return fail("robot profile repeats a capability id");
            capabilities.push_back(std::move(capability));
            skip_space();
            if (position_ < input_.size() && input_[position_] == ',') {
                ++position_;
                skip_space();
                if (position_ < input_.size() && input_[position_] == ']')
                    return fail("robot profile capabilities have a trailing comma");
                continue;
            }
            break;
        }
        if (position_ >= input_.size() || input_[position_++] != ']')
            return fail("robot profile capabilities array is incomplete");
        return true;
    }

    static bool valid_capability_id(const std::string& id) {
        if (id.empty() || id.size() > 64 || id.front() < 'a' || id.front() > 'z') return false;
        for (const char character : id) {
            if (!((character >= 'a' && character <= 'z') ||
                  (character >= '0' && character <= '9') || character == '.' ||
                  character == '_' || character == '-')) return false;
        }
        return true;
    }

    bool parse_object_value(unsigned depth) {
        ++position_;
        skip_space();
        if (position_ < input_.size() && input_[position_] == '}') {
            ++position_;
            return true;
        }
        std::set<std::string> keys;
        while (position_ < input_.size()) {
            std::string key;
            if (!parse_string(&key)) return false;
            if (!keys.insert(key).second) return fail("JSON object contains a duplicate key");
            if (reject_actuator_fields_ && is_forbidden_key(key))
                return fail("goal arguments contain an actuator-level field");
            skip_space();
            if (position_ >= input_.size() || input_[position_++] != ':') return fail("JSON object is missing ':'");
            if (!parse_value(depth)) return false;
            skip_space();
            if (position_ < input_.size() && input_[position_] == '}') {
                ++position_;
                return true;
            }
            if (position_ >= input_.size() || input_[position_++] != ',') return fail("JSON object is missing ',' or '}'");
            skip_space();
        }
        return fail("JSON object is incomplete");
    }

    bool parse_array(unsigned depth) {
        ++position_;
        skip_space();
        if (position_ < input_.size() && input_[position_] == ']') {
            ++position_;
            return true;
        }
        while (position_ < input_.size()) {
            if (!parse_value(depth)) return false;
            skip_space();
            if (position_ < input_.size() && input_[position_] == ']') {
                ++position_;
                return true;
            }
            if (position_ >= input_.size() || input_[position_++] != ',') return fail("JSON array is missing ',' or ']'");
            skip_space();
        }
        return fail("JSON array is incomplete");
    }

    static bool is_forbidden_key(const std::string& key) {
        static const std::set<std::string> forbidden{
            "joint_targets", "joint_positions", "target_position_rad", "actuators",
            "motors", "torques", "torque_nm", "velocity_rad_per_sec", "raw_commands"
        };
        std::string normalized = key;
        for (char& character : normalized) {
            if (character >= 'A' && character <= 'Z') character = static_cast<char>(character - 'A' + 'a');
        }
        return forbidden.find(normalized) != forbidden.end();
    }

    bool parse_string(std::string* decoded) {
        if (position_ >= input_.size() || input_[position_++] != '"') return fail("JSON string is missing a quote");
        while (position_ < input_.size()) {
            const unsigned char byte = static_cast<unsigned char>(input_[position_++]);
            if (byte == '"') return true;
            if (byte < 0x20) return fail("JSON string contains a control byte");
            if (byte == '\\') {
                if (position_ >= input_.size()) return fail("JSON escape is incomplete");
                const char escaped = input_[position_++];
                switch (escaped) {
                    case '"': case '\\': case '/': if (decoded) decoded->push_back(escaped); break;
                    case 'b': if (decoded) decoded->push_back('\b'); break;
                    case 'f': if (decoded) decoded->push_back('\f'); break;
                    case 'n': if (decoded) decoded->push_back('\n'); break;
                    case 'r': if (decoded) decoded->push_back('\r'); break;
                    case 't': if (decoded) decoded->push_back('\t'); break;
                    case 'u': {
                        std::uint16_t code_unit = 0;
                        if (!parse_hex_quad(code_unit)) return fail("JSON unicode escape is invalid");
                        std::uint32_t codepoint = code_unit;
                        if (code_unit >= 0xd800 && code_unit <= 0xdbff) {
                            if (position_ + 2 > input_.size() || input_[position_] != '\\' ||
                                input_[position_ + 1] != 'u') return fail("JSON high surrogate has no pair");
                            position_ += 2;
                            std::uint16_t low = 0;
                            if (!parse_hex_quad(low) || low < 0xdc00 || low > 0xdfff)
                                return fail("JSON surrogate pair is invalid");
                            codepoint = 0x10000 + ((static_cast<std::uint32_t>(code_unit) - 0xd800) << 10) +
                                (static_cast<std::uint32_t>(low) - 0xdc00);
                        } else if (code_unit >= 0xdc00 && code_unit <= 0xdfff) {
                            return fail("JSON low surrogate has no pair");
                        }
                        if (decoded) append_codepoint(*decoded, codepoint);
                        break;
                    }
                    default: return fail("JSON string contains an invalid escape");
                }
                continue;
            }
            if (byte < 0x80) {
                if (decoded) decoded->push_back(static_cast<char>(byte));
                continue;
            }
            const std::size_t start = position_ - 1;
            if (!skip_utf8_sequence(byte)) return fail("JSON string contains invalid UTF-8");
            if (decoded) decoded->append(input_.data() + start, position_ - start);
        }
        return fail("JSON string is incomplete");
    }

    bool parse_hex_quad(std::uint16_t& value) {
        if (input_.size() - position_ < 4) return false;
        value = 0;
        for (unsigned index = 0; index < 4; ++index) {
            const char digit = input_[position_++];
            value = static_cast<std::uint16_t>(value << 4);
            if (digit >= '0' && digit <= '9') value += static_cast<std::uint16_t>(digit - '0');
            else if (digit >= 'a' && digit <= 'f') value += static_cast<std::uint16_t>(digit - 'a' + 10);
            else if (digit >= 'A' && digit <= 'F') value += static_cast<std::uint16_t>(digit - 'A' + 10);
            else return false;
        }
        return true;
    }

    static void append_codepoint(std::string& output, std::uint32_t codepoint) {
        if (codepoint <= 0x7f) output.push_back(static_cast<char>(codepoint));
        else if (codepoint <= 0x7ff) {
            output.push_back(static_cast<char>(0xc0 | (codepoint >> 6)));
            output.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
        } else if (codepoint <= 0xffff) {
            output.push_back(static_cast<char>(0xe0 | (codepoint >> 12)));
            output.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f)));
            output.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
        } else {
            output.push_back(static_cast<char>(0xf0 | (codepoint >> 18)));
            output.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3f)));
            output.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f)));
            output.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
        }
    }

    bool skip_utf8_sequence(unsigned char first) {
        unsigned continuation_count = 0;
        std::uint32_t codepoint = 0;
        if (first >= 0xc2 && first <= 0xdf) { continuation_count = 1; codepoint = first & 0x1f; }
        else if (first >= 0xe0 && first <= 0xef) { continuation_count = 2; codepoint = first & 0x0f; }
        else if (first >= 0xf0 && first <= 0xf4) { continuation_count = 3; codepoint = first & 0x07; }
        else return false;
        if (input_.size() - position_ < continuation_count) return false;
        for (unsigned index = 0; index < continuation_count; ++index) {
            const unsigned char next = static_cast<unsigned char>(input_[position_++]);
            if ((next & 0xc0) != 0x80) return false;
            codepoint = (codepoint << 6) | (next & 0x3f);
        }
        return (continuation_count != 2 || codepoint >= 0x800) &&
               (continuation_count != 3 || codepoint >= 0x10000) &&
               !(codepoint >= 0xd800 && codepoint <= 0xdfff) && codepoint <= 0x10ffff;
    }

    bool parse_number(double* value = nullptr) {
        const std::size_t start = position_;
        if (input_[position_] == '-') ++position_;
        if (position_ >= input_.size()) return fail("JSON number is incomplete");
        if (input_[position_] == '0') {
            ++position_;
            if (position_ < input_.size() && input_[position_] >= '0' && input_[position_] <= '9')
                return fail("JSON number has a leading zero");
        } else {
            if (input_[position_] < '1' || input_[position_] > '9') return fail("JSON number is invalid");
            while (position_ < input_.size() && input_[position_] >= '0' && input_[position_] <= '9') ++position_;
        }
        if (position_ < input_.size() && input_[position_] == '.') {
            ++position_;
            const std::size_t start = position_;
            while (position_ < input_.size() && input_[position_] >= '0' && input_[position_] <= '9') ++position_;
            if (start == position_) return fail("JSON fraction has no digits");
        }
        if (position_ < input_.size() && (input_[position_] == 'e' || input_[position_] == 'E')) {
            ++position_;
            if (position_ < input_.size() && (input_[position_] == '+' || input_[position_] == '-')) ++position_;
            const std::size_t start = position_;
            while (position_ < input_.size() && input_[position_] >= '0' && input_[position_] <= '9') ++position_;
            if (start == position_) return fail("JSON exponent has no digits");
        }
        if (value != nullptr) {
            const std::string token(input_.substr(start, position_ - start));
            char* end = nullptr;
            *value = std::strtod(token.c_str(), &end);
            if (end != token.c_str() + token.size() || !std::isfinite(*value))
                return fail("JSON number is not finite");
        }
        return true;
    }

    bool parse_literal(std::string_view literal) {
        if (input_.substr(position_, literal.size()) != literal) return fail("JSON literal is invalid");
        position_ += literal.size();
        return true;
    }

    std::string_view input_;
    std::size_t position_{0};
    std::string error_;
    bool reject_actuator_fields_{true};
};

}  // namespace

bool validate_goal_arguments(std::string_view input, std::string& error) {
    if (input.empty() || input.size() > 768) {
        error = "goal argument JSON must be between 1 and 768 bytes";
        return false;
    }
    Parser parser(input);
    return parser.parse_object(error);
}

bool read_robot_profile(std::string_view input, RobotProfileContract& profile,
                        std::string& error) {
    if (input.empty() || input.size() > 1024 * 1024) {
        error = "robot profile JSON must be between 1 byte and 1 MiB";
        return false;
    }
    Parser parser(input);
    return parser.parse_robot_profile(profile, error);
}

}  // namespace asteroid::json
