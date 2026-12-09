#include "asteroid/json.hpp"

#include <cassert>
#include <string>

namespace {

std::string profile_with(const std::string& adapter, const std::string& action) {
    return "{\"schema_version\":1,"
           "\"robot_id\":\"asteroid.humanoid.reference\","
           "\"hardware_adapter\":{\"id\":\"" + adapter + "\","
           "\"interface_version\":1},"
           "\"coordinate_frame\":\"base\","
           "\"controlled_joints\":[\"left_elbow\"],"
           "\"capabilities\":[{\"id\":\"joint_state_feedback\","
           "\"interface_version\":1},{\"id\":\"motion.request\","
           "\"interface_version\":1}],"
           "\"motion_actions\":[" + action + "]}";
}

const std::string kValidAction =
    "{\"id\":\"humanoid.elbow.bend\","
    "\"description\":\"Gently bend the elbow and return it.\","
    "\"duration_ms\":5000,"
    "\"joint_offsets\":[{\"joint\":\"left_elbow\",\"offset_rad\":0.1}]}";

}  // namespace

int main() {
    asteroid::json::RobotProfileContract profile{};
    std::string error;
    assert(asteroid::json::read_robot_profile(
        profile_with("asteroid.virtual.reference", kValidAction), profile, error));
    assert(profile.motion_actions.size() == 1);
    assert(profile.motion_actions[0].id == "humanoid.elbow.bend");
    assert(profile.motion_actions[0].duration_ms == 5000);
    assert(profile.motion_actions[0].joint_offsets.size() == 1);

    error.clear();
    assert(!asteroid::json::read_robot_profile(
        profile_with("vendor.qnx", kValidAction), profile, error));
    assert(error.find("simulation-only") != std::string::npos);

    const std::string unknown_field =
        "{\"id\":\"humanoid.elbow.bend\","
        "\"description\":\"Gently bend the elbow and return it.\","
        "\"duration_ms\":5000,\"extra\":true,"
        "\"joint_offsets\":[{\"joint\":\"left_elbow\",\"offset_rad\":0.1}]}";
    error.clear();
    assert(!asteroid::json::read_robot_profile(
        profile_with("mujoco.tcp", unknown_field), profile, error));

    const std::string gripper_joint =
        "{\"id\":\"humanoid.elbow.bend\","
        "\"description\":\"Gently bend the elbow and return it.\","
        "\"duration_ms\":5000,"
        "\"joint_offsets\":[{\"joint\":\"left_gripper\",\"offset_rad\":0.1}]}";
    error.clear();
    assert(!asteroid::json::read_robot_profile(
        profile_with("mujoco.tcp", gripper_joint), profile, error));
    return 0;
}
