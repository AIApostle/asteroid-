#include "asteroid/supervisor/service_config.hpp"

#include <cassert>
#include <string>
#include <vector>

namespace {

bool parse(const std::string& text,
           std::vector<asteroid::supervisor::ManagedService>& services) {
    std::string error;
    return asteroid::supervisor::parse_service_config(text, services, error);
}

}  // namespace

int main() {
    using asteroid::supervisor::ManagedService;
    std::vector<ManagedService> services;
    const std::string out_of_order =
        "schema_version 1\n"
        "service action-wave asteroid.action.wave asteroid-action-wave "
        "/data/asteroid/bin/asteroid_humanoid_wave_action hardware,safety never "
        "asteroid-action-wave 0 /etc/asteroid/robot_profile.json\n"
        "service safety asteroid.safety asteroid-safety "
        "/data/asteroid/bin/asteroid_safety_service hardware never "
        "--policy /etc/asteroid/safety_policy.conf\n"
        "service hardware asteroid.hardware asteroid-hardware "
        "/data/asteroid/bin/asteroid_hardware_service - never "
        "--profile /etc/asteroid/robot_profile.json\n";
    assert(parse(out_of_order, services));
    assert(services.size() == 3);
    assert(services[0].id == "hardware");
    assert(services[1].id == "safety");
    assert(services[2].id == "action-wave");
    assert(services[2].arguments.size() == 3);

    const std::string action_services =
        "schema_version 1\n"
        "service hardware asteroid.hardware asteroid-hardware "
        "/data/asteroid/bin/asteroid_hardware_service - never\n"
        "service safety asteroid.safety asteroid-safety "
        "/data/asteroid/bin/asteroid_safety_service hardware never\n"
        "service action-wave asteroid.action.wave asteroid-action-wave "
        "/data/asteroid/bin/asteroid_humanoid_wave_action hardware,safety never "
        "asteroid-action-wave 0 /etc/asteroid/robot_profile.json\n"
        "service action-gripper asteroid.action.gripper asteroid-action-gripper "
        "/data/asteroid/bin/asteroid_gripper_action hardware,safety never "
        "asteroid-action-gripper 0 /etc/asteroid/robot_profile.json\n"
        "service action-profile-motion asteroid.action.profile-motion "
        "asteroid-action-profile-motion "
        "/data/asteroid/bin/asteroid_profile_motion_action hardware,safety never "
        "asteroid-action-profile-motion 0 /etc/asteroid/robot_profile.json\n";
    assert(parse(action_services, services));
    assert(services.size() == 5);
    assert(services[0].id == "hardware");
    assert(services[1].id == "safety");
    assert(services[2].id == "action-wave");
    assert(services[2].arguments.size() == 3);
    assert(services[2].arguments[0] == "asteroid-action-wave");
    assert(services[2].arguments[2] == "/etc/asteroid/robot_profile.json");
    assert(services[3].id == "action-gripper");
    assert(services[4].id == "action-profile-motion");

    assert(!parse("service hardware asteroid.hardware asteroid-hardware "
                  "/data/asteroid/bin/asteroid_hardware_service - never\n",
                  services));
    assert(!parse("schema_version 1\nschema_version 1\n"
                  "service hardware asteroid.hardware asteroid-hardware "
                  "/data/asteroid/bin/asteroid_hardware_service - never\n",
                  services));
    assert(!parse("schema_version 1\n"
                  "service hardware asteroid.hardware asteroid-hardware "
                  "/data/asteroid/bin/asteroid_hardware_service unknown never\n",
                  services));
    assert(!parse("schema_version 1\n"
                  "service hardware asteroid.hardware asteroid-hardware "
                  "/data/asteroid/bin/asteroid_hardware_service hardware never\n",
                  services));
    assert(!parse("schema_version 1\n"
                  "service hardware asteroid.hardware asteroid-hardware "
                  "/data/asteroid/bin/asteroid_hardware_service safety never\n"
                  "service safety asteroid.safety asteroid-safety "
                  "/data/asteroid/bin/asteroid_safety_service hardware never\n",
                  services));
    assert(!parse("schema_version 1\n"
                  "service hardware asteroid.hardware asteroid-hardware "
                  "/data/asteroid/bin/asteroid_hardware_service - restart\n",
                  services));
    assert(!parse("schema_version 1\n"
                  "service duplicate asteroid.hardware asteroid-hardware "
                  "/data/asteroid/bin/asteroid_hardware_service - never\n"
                  "service duplicate asteroid.safety asteroid-safety "
                  "/data/asteroid/bin/asteroid_safety_service - never\n",
                  services));
    return 0;
}
