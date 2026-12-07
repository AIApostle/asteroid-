#include "asteroid/ipc/protocol.hpp"
#include "asteroid/ipc/qnx_client.hpp"
#include "asteroid/safety/qnx_payloads.hpp"

#include <cstring>
#include <cstdint>
#include <iostream>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <string_view>
#include <unistd.h>
#include <time.h>

namespace {

std::uint64_t monotonic_now_ns() {
    timespec now{};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
    return static_cast<std::uint64_t>(now.tv_sec) * 1'000'000'000ULL +
           static_cast<std::uint64_t>(now.tv_nsec);
}

void set_name(char (&destination)[asteroid::safety::qnx::kIdentifierBytes],
              const char* source) {
    std::strncpy(destination, source, sizeof(destination) - 1);
}

}  // namespace

int main(int argc, char** argv) {
    const bool shutdown = argc == 2 && std::string_view(argv[1]) == "--shutdown";
    const bool gripper_command = argc == 3 && std::string_view(argv[1]) == "--gripper-open";
    if (argc != 1 && !shutdown && !gripper_command) {
        std::cerr << "usage: asteroid_safety_probe [--shutdown|--gripper-open <meters>]\n";
        return 2;
    }
    asteroid::ipc::Response response{};
    if (shutdown) {
        if (!asteroid::ipc::send_request(asteroid::ipc::Operation::shutdown, {}, response,
                                         asteroid::ipc::kSafetyServiceName)) return 1;
        std::cout << "Safety service stopping\n";
        return 0;
    }

    if (gripper_command) {
        char* end = nullptr;
        errno = 0;
        const double target_opening = std::strtod(argv[2], &end);
        if (errno != 0 || end == argv[2] || *end != '\0' || !std::isfinite(target_opening)) {
            std::cerr << "gripper opening must be a finite number of meters\n";
            return 2;
        }
        asteroid::safety::qnx::GripperRequestPayload gripper{};
        gripper.interface_version = 1;
        gripper.request_id = static_cast<std::uint64_t>(getpid());
        gripper.created_time_monotonic_ns = monotonic_now_ns();
        gripper.trajectory_duration_ns = 2'000'000'000ULL;
        gripper.target_opening_meters = target_opening;
        const std::string_view wire(reinterpret_cast<const char*>(&gripper), sizeof(gripper));
        if (!asteroid::ipc::send_request(asteroid::ipc::Operation::validate_gripper, wire,
                                         response, asteroid::ipc::kSafetyServiceName)) return 1;
        if (response.payload_size != sizeof(asteroid::safety::qnx::ValidationResultPayload)) {
            std::cerr << "Safety Service returned an invalid gripper validation result\n";
            return 1;
        }
        asteroid::safety::qnx::ValidationResultPayload result{};
        std::memcpy(&result, response.payload, sizeof(result));
        std::cout << "rejection_code=" << result.rejection_code << " detail="
                  << result.detail << '\n';
        return result.rejection_code == 0 ? 0 : 3;
    }

    asteroid::safety::qnx::MotionRequestPayload request{};
    request.interface_version = 1;
    request.joint_count = 19;
    request.request_id = static_cast<std::uint64_t>(getpid());
    request.created_time_monotonic_ns = monotonic_now_ns();
    request.trajectory_duration_ns = 1'000'000'000ULL;
    const char* const names[] = {
        "left_hip_yaw", "left_hip_roll", "left_hip_pitch", "left_knee", "left_ankle",
        "right_hip_yaw", "right_hip_roll", "right_hip_pitch", "right_knee", "right_ankle",
        "torso", "left_shoulder_pitch", "left_shoulder_roll", "left_shoulder_yaw",
        "left_elbow", "right_shoulder_pitch", "right_shoulder_roll",
        "right_shoulder_yaw", "right_elbow",
    };
    for (std::size_t index = 0; index < request.joint_count; ++index) {
        set_name(request.joints[index].name, names[index]);
    }
    request.joints[0].target_position_rad = 0.25;
    request.joints[0].target_velocity_rad_per_sec = 0.2;
    const std::string_view payload(reinterpret_cast<const char*>(&request), sizeof(request));
    if (!asteroid::ipc::send_request(asteroid::ipc::Operation::validate_motion, payload,
                                     response, asteroid::ipc::kSafetyServiceName)) return 1;
    if (response.payload_size != sizeof(asteroid::safety::qnx::ValidationResultPayload)) {
        std::cerr << "Safety service returned an invalid validation result\n";
        return 1;
    }
    asteroid::safety::qnx::ValidationResultPayload result{};
    std::memcpy(&result, response.payload, sizeof(result));
    std::cout << "rejection_code=" << result.rejection_code << " detail="
              << result.detail << '\n';
    return 0;
}
