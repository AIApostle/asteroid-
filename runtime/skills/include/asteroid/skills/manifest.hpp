#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace asteroid::skills {

struct CapabilityRequirement {
    std::string id;
    std::uint32_t interface_version{0};
};

struct Manifest {
    std::uint32_t schema_version{0};
    std::string id;
    std::string version;
    std::string description;
    std::string executable;
    std::string runtime_min_version;
    std::string runtime_max_version;
    std::vector<CapabilityRequirement> required_capabilities;
    std::vector<std::string> required_joints;
    std::vector<std::string> permissions;
    std::vector<std::string> dependencies;
    std::vector<std::string> safety_requirements;
    std::uint32_t memory_limit_mb{0};
    std::uint32_t cpu_limit_percent{0};
    std::uint32_t goal_api_version{0};
    std::vector<std::string> goal_actions;
    std::string goal_schema_json;
};

bool load_manifest(const std::filesystem::path& package_path, Manifest& manifest,
                   std::string& error);
bool validate_package(const std::filesystem::path& package_path, Manifest& manifest,
                      std::string& error);
bool valid_skill_id(const std::string& id);
bool valid_skill_version(const std::string& version);

}  // namespace asteroid::skills
