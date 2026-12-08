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
        "service skills asteroid.skill-manager asteroid-skill-manager "
        "/data/asteroid/bin/asteroid_skill_manager hardware,safety never "
        "--root /var/asteroid/skills\n"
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
    assert(services[2].id == "skills");
    assert(services[2].arguments.size() == 2);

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
