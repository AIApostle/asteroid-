#include "asteroid/hardware/capabilities.hpp"

#include <cmath>
#include <unordered_set>

namespace asteroid::hardware {
namespace {

bool fail(HardwareError& error, HardwareErrorCode code, const char* detail) {
    error.code = code;
    error.detail = detail;
    return false;
}

bool valid_identifier(const std::string& value) {
    if (value.empty()) {
        return false;
    }
    for (const char character : value) {
        const bool valid = (character >= 'a' && character <= 'z') ||
                           (character >= '0' && character <= '9') || character == '.' ||
                           character == '_' || character == '-';
        if (!valid) {
            return false;
        }
    }
    return true;
}

}  // namespace

bool CapabilitySet::supports(const CapabilityRequirement& requirement) const {
    for (const Capability& capability : provided) {
        if (capability.id == requirement.id &&
            capability.interface_version == requirement.interface_version) {
            return true;
        }
    }
    return false;
}

bool validate_capabilities(const CapabilitySet& capabilities, HardwareError& error) {
    if (capabilities.schema_version != kCapabilitySchemaVersion) {
        return fail(error, HardwareErrorCode::malformed_state,
                    "unsupported capability schema version");
    }

    std::unordered_set<std::string> identifiers;
    for (const Capability& capability : capabilities.provided) {
        if (!valid_identifier(capability.id) || capability.interface_version == 0) {
            return fail(error, HardwareErrorCode::malformed_state,
                        "capability id or interface version is invalid");
        }
        if (!identifiers.insert(capability.id).second) {
            return fail(error, HardwareErrorCode::malformed_state,
                        "capability ids must be unique");
        }
    }

    error = {};
    return true;
}

bool validate_joint_state(const JointState& state, HardwareError& error) {
    if (state.interface_version != 1 || state.sample_time_monotonic_ns == 0 ||
        state.coordinate_frame.empty() || state.joint_names.empty() ||
        state.joint_names.size() != state.position_rad.size() ||
        state.joint_names.size() != state.velocity_rad_per_sec.size()) {
        return fail(error, HardwareErrorCode::malformed_state,
                    "joint state metadata or array lengths are invalid");
    }

    std::unordered_set<std::string> joint_names;
    for (std::size_t index = 0; index < state.joint_names.size(); ++index) {
        if (state.joint_names[index].empty() || !joint_names.insert(state.joint_names[index]).second ||
            !std::isfinite(state.position_rad[index]) ||
            !std::isfinite(state.velocity_rad_per_sec[index])) {
            return fail(error, HardwareErrorCode::malformed_state,
                        "joint names must be unique and state values finite");
        }
    }

    error = {};
    return true;
}

bool validate_gripper_state(const GripperState& state, HardwareError& error) {
    if (state.interface_version != 1 || state.sample_time_monotonic_ns == 0 ||
        !std::isfinite(state.opening_meters) || state.opening_meters < 0.0 ||
        !std::isfinite(state.effort_newtons) || state.effort_newtons < 0.0) {
        return fail(error, HardwareErrorCode::malformed_state,
                    "gripper state metadata or values are invalid");
    }

    error = {};
    return true;
}

bool validate_gripper_command(const GripperCommand& command, HardwareError& error) {
    if (command.interface_version != 1 || command.trajectory_duration_ns < 1'000'000ULL ||
        command.trajectory_duration_ns > 60'000'000'000ULL ||
        !std::isfinite(command.target_opening_meters) || command.target_opening_meters < 0.0) {
        return fail(error, HardwareErrorCode::malformed_state,
                    "gripper command metadata or target is invalid");
    }
    error = {};
    return true;
}

}  // namespace asteroid::hardware
