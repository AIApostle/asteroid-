#include "asteroid/hardware/virtual_reference_adapter.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <unordered_set>
#include <utility>

namespace asteroid::hardware {
namespace {

std::uint64_t monotonic_now_ns() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

bool has_capability(const CapabilitySet& capabilities, const char* id) {
    return capabilities.supports({id, 1});
}

}  // namespace

VirtualReferenceAdapter::VirtualReferenceAdapter(
    std::vector<std::string> joint_names,
    std::vector<std::string> gripper_joint_names,
    std::string coordinate_frame,
    bool camera_enabled)
    : coordinate_frame_(std::move(coordinate_frame)) {
    capabilities_.provided = {
        {kManipulatorCapability, 1},
        {kJointStateCapability, 1},
        {kMotionRequestCapability, 1},
    };
    if (camera_enabled) {
        capabilities_.provided.push_back({kCameraFrameCapability, 1});
    }
    if (!gripper_joint_names.empty()) {
        capabilities_.provided.push_back({kGripperCapability, 1});
        capabilities_.provided.push_back({kGripperCommandCapability, 1});
    }
    joint_state_.coordinate_frame = coordinate_frame_;
    joint_state_.joint_names = std::move(joint_names);
    joint_state_.position_rad.resize(joint_state_.joint_names.size(), 0.0);
    joint_state_.velocity_rad_per_sec.resize(joint_state_.joint_names.size(), 0.0);
    joint_state_.sample_time_monotonic_ns = monotonic_now_ns();
    gripper_state_.sample_time_monotonic_ns = joint_state_.sample_time_monotonic_ns;
    gripper_state_.opening_meters = 0.09;
}

const CapabilitySet& VirtualReferenceAdapter::capabilities() const {
    return capabilities_;
}

HardwareError VirtualReferenceAdapter::read_joint_state(JointState& state) {
    state = joint_state_;
    state.sample_time_monotonic_ns = monotonic_now_ns();
    return {};
}

HardwareError VirtualReferenceAdapter::read_gripper_state(GripperState& state) {
    if (!has_capability(capabilities_, kGripperCapability)) {
        return {HardwareErrorCode::unsupported_capability,
                "virtual reference profile has no gripper"};
    }
    state = gripper_state_;
    state.sample_time_monotonic_ns = monotonic_now_ns();
    return {};
}

HardwareError VirtualReferenceAdapter::read_camera_frame(CameraFrame& frame) {
    constexpr char path[] = "/tmp/asteroid-camera-frame.png";
    constexpr std::size_t maximum_image_size = 4 * 1024 * 1024;
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return {HardwareErrorCode::unavailable,
                "host webcam frame is unavailable; request a fresh frame through Asteroid"};
    }
    input.seekg(0, std::ios::end);
    const std::streamoff size = input.tellg();
    if (size <= 8 || static_cast<std::uint64_t>(size) > maximum_image_size) {
        std::remove(path);
        return {HardwareErrorCode::malformed_state,
                "host webcam frame size is invalid"};
    }
    input.seekg(0, std::ios::beg);
    CameraFrame received{};
    received.data.resize(static_cast<std::size_t>(size));
    if (!input.read(reinterpret_cast<char*>(received.data.data()),
                    static_cast<std::streamsize>(size))) {
        std::remove(path);
        return {HardwareErrorCode::unavailable,
                "could not read host webcam frame"};
    }
    constexpr std::uint8_t png_signature[] = {
        0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a
    };
    if (std::memcmp(received.data.data(), png_signature, sizeof(png_signature)) != 0) {
        std::remove(path);
        return {HardwareErrorCode::malformed_state,
                "host webcam frame is not a PNG image"};
    }
    if (std::remove(path) != 0) {
        return {HardwareErrorCode::unavailable,
                "could not remove the consumed host webcam frame"};
    }
    received.sample_time_monotonic_ns = monotonic_now_ns();
    received.camera_id = "host-webcam";
    received.media_type = "image/png";
    frame = std::move(received);
    return {};
}

HardwareError VirtualReferenceAdapter::command_joint_targets(const JointCommand& command) {
    if (!has_capability(capabilities_, kMotionRequestCapability)) {
        return {HardwareErrorCode::unsupported_capability,
                "virtual reference profile does not support motion requests"};
    }
    if (command.interface_version != 1 || command.trajectory_duration_ns == 0 ||
        command.trajectory_duration_ns > 60'000'000'000ULL ||
        command.joint_names.empty() ||
        command.joint_names.size() != command.target_position_rad.size() ||
        command.joint_names.size() != command.target_velocity_rad_per_sec.size()) {
        return {HardwareErrorCode::malformed_state, "joint command metadata is invalid"};
    }

    std::unordered_set<std::string> seen;
    for (std::size_t command_index = 0;
         command_index < command.joint_names.size(); ++command_index) {
        const auto& name = command.joint_names[command_index];
        const auto joint = std::find(joint_state_.joint_names.begin(),
                                     joint_state_.joint_names.end(), name);
        if (joint == joint_state_.joint_names.end() || !seen.insert(name).second ||
            !std::isfinite(command.target_position_rad[command_index]) ||
            !std::isfinite(command.target_velocity_rad_per_sec[command_index])) {
            return {HardwareErrorCode::malformed_state,
                    "joint command contains an unknown, duplicate, or non-finite target"};
        }
    }

    for (std::size_t command_index = 0;
         command_index < command.joint_names.size(); ++command_index) {
        const auto joint = std::find(joint_state_.joint_names.begin(),
                                     joint_state_.joint_names.end(),
                                     command.joint_names[command_index]);
        const auto state_index = static_cast<std::size_t>(
            std::distance(joint_state_.joint_names.begin(), joint));
        joint_state_.position_rad[state_index] = command.target_position_rad[command_index];
        joint_state_.velocity_rad_per_sec[state_index] = 0.0;
    }
    joint_state_.sample_time_monotonic_ns = monotonic_now_ns();
    return {};
}

HardwareError VirtualReferenceAdapter::command_gripper(const GripperCommand& command) {
    if (!has_capability(capabilities_, "gripper.command")) {
        return {HardwareErrorCode::unsupported_capability,
                "virtual reference profile does not support gripper commands"};
    }
    HardwareError error{};
    if (!validate_gripper_command(command, error)) {
        return error;
    }
    gripper_state_.opening_meters = command.target_opening_meters;
    gripper_state_.effort_newtons = 0.0;
    gripper_state_.sample_time_monotonic_ns = monotonic_now_ns();
    return {};
}

}  // namespace asteroid::hardware
