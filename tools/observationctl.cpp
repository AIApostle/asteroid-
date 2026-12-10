#include "asteroid/hardware/qnx_payloads.hpp"
#include "asteroid/ipc/protocol.hpp"
#include "asteroid/ipc/qnx_client.hpp"
#include "asteroid/json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

bool fixed_string(const char* bytes, std::size_t capacity, std::string& value) {
    const void* terminator = std::memchr(bytes, '\0', capacity);
    if (terminator == nullptr || terminator == bytes) return false;
    value.assign(bytes, static_cast<const char*>(terminator) - bytes);
    return true;
}

bool has_capability(const asteroid::json::RobotProfileContract& profile,
                    std::string_view id) {
    return std::any_of(profile.capabilities.begin(), profile.capabilities.end(),
        [id](const auto& capability) {
            return capability.id == id && capability.interface_version == 1;
        });
}

bool read_profile(asteroid::json::RobotProfileContract& profile) {
    std::ifstream input("/etc/asteroid/robot_profile.json", std::ios::binary);
    if (!input) return false;
    const std::string contents((std::istreambuf_iterator<char>(input)),
                               std::istreambuf_iterator<char>());
    std::string error;
    return asteroid::json::read_robot_profile(contents, profile, error);
}

std::string base64_encode(const std::vector<std::uint8_t>& data) {
    constexpr char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string output;
    output.reserve((data.size() + 2) / 3 * 4);
    for (std::size_t offset = 0; offset < data.size(); offset += 3) {
        const std::uint32_t a = data[offset];
        const std::uint32_t b = offset + 1 < data.size() ? data[offset + 1] : 0;
        const std::uint32_t c = offset + 2 < data.size() ? data[offset + 2] : 0;
        const std::uint32_t value = (a << 16) | (b << 8) | c;
        output.push_back(alphabet[(value >> 18) & 63]);
        output.push_back(alphabet[(value >> 12) & 63]);
        output.push_back(offset + 1 < data.size() ? alphabet[(value >> 6) & 63] : '=');
        output.push_back(offset + 2 < data.size() ? alphabet[value & 63] : '=');
    }
    return output;
}

void print_json_string(std::string_view value) {
    std::cout << '"';
    for (const unsigned char character : value) {
        switch (character) {
        case '"': std::cout << "\\\""; break;
        case '\\': std::cout << "\\\\"; break;
        case '\b': std::cout << "\\b"; break;
        case '\f': std::cout << "\\f"; break;
        case '\n': std::cout << "\\n"; break;
        case '\r': std::cout << "\\r"; break;
        case '\t': std::cout << "\\t"; break;
        default:
            if (character < 0x20) {
                constexpr char digits[] = "0123456789abcdef";
                std::cout << "\\u00" << digits[character >> 4]
                          << digits[character & 0x0f];
            } else {
                std::cout << static_cast<char>(character);
            }
        }
    }
    std::cout << '"';
}

bool read_camera(std::vector<std::uint8_t>& image, std::string& camera_id,
                 std::string& media_type, std::uint64_t& sample_time) {
    using Request = asteroid::hardware::qnx::CameraFrameChunkRequest;
    using Chunk = asteroid::hardware::qnx::CameraFrameChunkPayload;
    constexpr std::size_t maximum_image_size = 4 * 1024 * 1024;
    std::uint32_t frame_id = 0;
    std::uint32_t offset = 0;
    std::uint32_t total_size = 0;
    do {
        Request request{frame_id, offset};
        asteroid::ipc::Response response{};
        const std::string_view payload(reinterpret_cast<const char*>(&request),
                                       sizeof(request));
        if (!asteroid::ipc::send_request(
                asteroid::ipc::Operation::read_camera_frame_chunk,
                payload, response, asteroid::ipc::kHardwareServiceName) ||
            response.payload_size != sizeof(Chunk)) {
            return false;
        }
        Chunk chunk{};
        std::memcpy(&chunk, response.payload, sizeof(chunk));
        std::string chunk_camera_id;
        std::string chunk_media_type;
        if (chunk.frame_id == 0 || chunk.total_size == 0 ||
            chunk.total_size > maximum_image_size || chunk.offset != offset ||
            offset > chunk.total_size ||
            chunk.chunk_size == 0 ||
            chunk.chunk_size > asteroid::hardware::qnx::kCameraFrameChunkBytes ||
            chunk.chunk_size > chunk.total_size - offset ||
            !fixed_string(chunk.camera_id, sizeof(chunk.camera_id), chunk_camera_id) ||
            !fixed_string(chunk.media_type, sizeof(chunk.media_type), chunk_media_type)) {
            return false;
        }
        if (frame_id == 0) {
            frame_id = chunk.frame_id;
            total_size = chunk.total_size;
            camera_id = chunk_camera_id;
            media_type = chunk_media_type;
            sample_time = chunk.sample_time_monotonic_ns;
            image.reserve(total_size);
        } else if (chunk.frame_id != frame_id || chunk.total_size != total_size ||
                   chunk_camera_id != camera_id || chunk_media_type != media_type ||
                   chunk.sample_time_monotonic_ns != sample_time) {
            return false;
        }
        image.insert(image.end(), chunk.bytes, chunk.bytes + chunk.chunk_size);
        offset += chunk.chunk_size;
    } while (offset < total_size);

    constexpr std::uint8_t png_signature[] =
        {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    return media_type == "image/png" && image.size() == total_size &&
        image.size() >= sizeof(png_signature) &&
        std::memcmp(image.data(), png_signature, sizeof(png_signature)) == 0;
}

bool read_joint_state(asteroid::hardware::qnx::JointStatePayload& state) {
    asteroid::ipc::Response response{};
    if (!asteroid::ipc::send_request(asteroid::ipc::Operation::read_joint_state, {},
                                     response, asteroid::ipc::kHardwareServiceName) ||
        response.payload_size != sizeof(state)) {
        return false;
    }
    std::memcpy(&state, response.payload, sizeof(state));
    if (state.interface_version != 1 || state.count == 0 ||
        state.count > asteroid::hardware::qnx::kMaximumJoints) {
        return false;
    }
    for (std::uint32_t index = 0; index < state.count; ++index) {
        if (!std::isfinite(state.joints[index].position_rad) ||
            !std::isfinite(state.joints[index].velocity_rad_per_sec)) {
            return false;
        }
    }
    return true;
}

bool read_gripper_state(asteroid::hardware::qnx::GripperStatePayload& state) {
    asteroid::ipc::Response response{};
    if (!asteroid::ipc::send_request(asteroid::ipc::Operation::read_gripper_state, {},
                                     response, asteroid::ipc::kHardwareServiceName) ||
        response.payload_size != sizeof(state)) {
        return false;
    }
    std::memcpy(&state, response.payload, sizeof(state));
    return state.interface_version == 1 && std::isfinite(state.opening_meters) &&
        std::isfinite(state.effort_newtons) && state.opening_meters >= 0.0 &&
        state.effort_newtons >= 0.0;
}

int capture() {
    asteroid::json::RobotProfileContract profile{};
    if (!read_profile(profile) || !has_capability(profile, "camera.frame")) {
        std::cerr << "asteroid_observationctl: active profile has no camera.frame@1 capability\n";
        return 1;
    }
    std::vector<std::uint8_t> image;
    std::string camera_id;
    std::string media_type;
    std::uint64_t camera_time = 0;
    asteroid::hardware::qnx::JointStatePayload joints{};
    if (!read_camera(image, camera_id, media_type, camera_time) ||
        !read_joint_state(joints)) {
        std::cerr << "asteroid_observationctl: could not read a fresh camera frame and joint state\n";
        return 1;
    }
    std::string coordinate_frame;
    if (!fixed_string(joints.coordinate_frame, sizeof(joints.coordinate_frame),
                      coordinate_frame)) {
        std::cerr << "asteroid_observationctl: hardware returned an invalid coordinate frame\n";
        return 1;
    }
    asteroid::hardware::qnx::GripperStatePayload gripper{};
    const bool has_gripper = has_capability(profile, "gripper");
    if (has_gripper && !read_gripper_state(gripper)) {
        std::cerr << "asteroid_observationctl: could not read gripper state\n";
        return 1;
    }
    std::vector<std::string> joint_names;
    joint_names.reserve(joints.count);
    for (std::uint32_t index = 0; index < joints.count; ++index) {
        std::string name;
        if (!fixed_string(joints.joints[index].name, sizeof(joints.joints[index].name),
                          name)) {
            std::cerr << "asteroid_observationctl: hardware returned an invalid joint name\n";
            return 1;
        }
        joint_names.push_back(std::move(name));
    }

    std::cout << std::setprecision(17);
    std::cout << "{\"schema_version\":1,\"robot_profile_id\":";
    print_json_string(profile.robot_id);
    std::cout << ",\"observation\":{\"images\":[{\"camera_id\":";
    print_json_string(camera_id);
    std::cout << ",\"media_type\":";
    print_json_string(media_type);
    std::cout << ",\"data_base64\":\"" << base64_encode(image)
              << "\"}],\"state\":{\"coordinate_frame\":";
    print_json_string(coordinate_frame);
    std::cout << ",\"timestamp_monotonic_ns\":" << camera_time << ",\"joints\":[";
    for (std::uint32_t index = 0; index < joints.count; ++index) {
        if (index != 0) std::cout << ',';
        std::cout << "{\"name\":";
        print_json_string(joint_names[index]);
        std::cout << ",\"position_rad\":" << joints.joints[index].position_rad
                  << ",\"velocity_rad_per_sec\":"
                  << joints.joints[index].velocity_rad_per_sec << '}';
    }
    std::cout << ']';
    if (has_gripper) {
        std::cout << ",\"gripper\":{\"opening_meters\":" << gripper.opening_meters
                  << ",\"effort_newtons\":" << gripper.effort_newtons << '}';
    }
    std::cout << "}}}\n";
    return std::cout ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2 || std::string_view(argv[1]) != "capture") {
        std::cerr << "usage: asteroid_observationctl capture\n";
        return 2;
    }
    return capture();
}
