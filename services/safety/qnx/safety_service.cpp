#include "asteroid/hardware/qnx_payloads.hpp"
#include "asteroid/ipc/protocol.hpp"
#include "asteroid/ipc/qnx_client.hpp"
#include "asteroid/json.hpp"
#include "asteroid/log.hpp"
#include "asteroid/security/identity_policy.hpp"
#include "asteroid/safety/motion_validator.hpp"
#include "asteroid/safety/qnx_payloads.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>
#include <vector>

namespace {

using asteroid::ipc::Operation;
using asteroid::ipc::Request;
using asteroid::ipc::Response;
using asteroid::ipc::Status;
using asteroid::safety::Rejection;
using asteroid::safety::SafetyPolicy;
using asteroid::safety::qnx::GripperRequestPayload;
using asteroid::safety::qnx::MotionRequestPayload;
using asteroid::safety::qnx::ValidationResultPayload;

union ReceiveBuffer {
    Request request;
    _pulse pulse;
};

std::string trim(const std::string& value) {
    const std::size_t first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const std::size_t last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

bool parse_u64(const std::string& text, std::uint64_t& value) {
    if (text.empty() || text[0] == '-') return false;
    char* end = nullptr;
    errno = 0;
    const unsigned long long parsed = std::strtoull(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0') return false;
    value = static_cast<std::uint64_t>(parsed);
    return true;
}

bool parse_double(const std::string& text, double& value) {
    if (text.empty()) return false;
    char* end = nullptr;
    errno = 0;
    value = std::strtod(text.c_str(), &end);
    return errno == 0 && end != text.c_str() && *end == '\0';
}

bool parse_bool(const std::string& value, bool& result) {
    if (value == "true") { result = true; return true; }
    if (value == "false") { result = false; return true; }
    return false;
}

bool parse_policy(const char* path, SafetyPolicy& policy, bool& robot_enabled,
                  bool& emergency_stop_active, std::string& error) {
    std::ifstream input(path);
    if (!input) {
        error = "could not open safety policy";
        return false;
    }
    bool have_version = false;
    bool have_request_age = false;
    bool have_state_age = false;
    bool have_enabled = false;
    bool have_estop = false;
    bool have_gripper_limit = false;
    std::string line;
    std::size_t line_number = 0;
    while (std::getline(input, line)) {
        ++line_number;
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const std::size_t equals = line.find('=');
        if (equals == std::string::npos) {
            error = "policy line " + std::to_string(line_number) + " has no '='";
            return false;
        }
        const std::string key = trim(line.substr(0, equals));
        const std::string value = trim(line.substr(equals + 1));
        std::uint64_t integer = 0;
        if (key == "schema_version") {
            if (have_version || value != "1") { error = "invalid or duplicate schema_version"; return false; }
            have_version = true;
        } else if (key == "maximum_request_age_ns") {
            if (have_request_age || !parse_u64(value, integer)) { error = "invalid maximum_request_age_ns"; return false; }
            policy.maximum_request_age_ns = integer;
            have_request_age = true;
        } else if (key == "maximum_state_age_ns") {
            if (have_state_age || !parse_u64(value, integer)) { error = "invalid maximum_state_age_ns"; return false; }
            policy.maximum_state_age_ns = integer;
            have_state_age = true;
        } else if (key == "robot_enabled") {
            if (have_enabled || !parse_bool(value, robot_enabled)) { error = "invalid robot_enabled"; return false; }
            have_enabled = true;
        } else if (key == "emergency_stop_active") {
            if (have_estop || !parse_bool(value, emergency_stop_active)) { error = "invalid emergency_stop_active"; return false; }
            have_estop = true;
        } else if (key == "joint_limit") {
            std::istringstream fields(value);
            std::string name, minimum, maximum, velocity, acceleration, extra;
            if (!std::getline(fields, name, ',') || !std::getline(fields, minimum, ',') ||
                !std::getline(fields, maximum, ',') || !std::getline(fields, velocity, ',') ||
                !std::getline(fields, acceleration, ',') || std::getline(fields, extra, ',')) {
                error = "joint_limit must contain name,min,max,max_velocity,max_acceleration";
                return false;
            }
            asteroid::safety::JointLimit limit{};
            limit.joint_name = trim(name);
            if (!parse_double(trim(minimum), limit.minimum_position_rad) ||
                !parse_double(trim(maximum), limit.maximum_position_rad) ||
                !parse_double(trim(velocity), limit.maximum_velocity_rad_per_sec) ||
                !parse_double(trim(acceleration), limit.maximum_acceleration_rad_per_sec2)) {
                error = "joint_limit contains an invalid numeric value";
                return false;
            }
            policy.joint_limits.push_back(limit);
        } else if (key == "gripper_limit") {
            if (have_gripper_limit) {
                error = "duplicate gripper_limit";
                return false;
            }
            std::istringstream fields(value);
            std::string minimum, maximum, velocity, acceleration, extra;
            if (!std::getline(fields, minimum, ',') || !std::getline(fields, maximum, ',') ||
                !std::getline(fields, velocity, ',') ||
                !std::getline(fields, acceleration, ',') || std::getline(fields, extra, ',')) {
                error = "gripper_limit must contain min,max,max_velocity,max_acceleration";
                return false;
            }
            asteroid::safety::GripperLimit limit{};
            if (!parse_double(trim(minimum), limit.minimum_opening_meters) ||
                !parse_double(trim(maximum), limit.maximum_opening_meters) ||
                !parse_double(trim(velocity), limit.maximum_velocity_meters_per_sec) ||
                !parse_double(trim(acceleration), limit.maximum_acceleration_meters_per_sec2)) {
                error = "gripper_limit contains an invalid numeric value";
                return false;
            }
            policy.gripper_limit = limit;
            have_gripper_limit = true;
        } else {
            error = "unknown policy key: " + key;
            return false;
        }
    }
    if (!input.eof() || !have_version || !have_request_age || !have_state_age ||
        !have_enabled || !have_estop) {
        error = "policy is incomplete or could not be read";
        return false;
    }
    const Rejection invalid = asteroid::safety::validate_policy(policy);
    if (invalid) {
        error = invalid.detail;
        return false;
    }
    if (policy.joint_limits.size() > asteroid::hardware::qnx::kMaximumJoints) {
        error = "policy exceeds the supported joint count";
        return false;
    }
    return true;
}

bool validate_profile_policy(const char* profile_path, const SafetyPolicy& policy,
                             std::string& error) {
    std::ifstream input(profile_path, std::ios::binary);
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
    if (!input.read(&contents[0], static_cast<std::streamsize>(size))) {
        error = "could not read robot profile";
        return false;
    }
    asteroid::json::RobotProfileContract profile{};
    if (!asteroid::json::read_robot_profile(contents, profile, error)) return false;
    if (policy.joint_limits.size() != profile.controlled_joints.size()) {
        error = "Safety policy joint count does not match robot profile";
        return false;
    }
    for (std::size_t index = 0; index < policy.joint_limits.size(); ++index) {
        if (policy.joint_limits[index].joint_name != profile.controlled_joints[index]) {
            error = "Safety policy joint order does not match robot profile";
            return false;
        }
    }
    if (policy.gripper_limit.has_value() != !profile.gripper_joints.empty()) {
        error = "Safety policy gripper limit does not match robot profile";
        return false;
    }
    return true;
}

bool copy_name(const char (&source)[asteroid::hardware::qnx::kIdentifierBytes],
               std::string& destination) {
    const void* terminator = std::memchr(source, '\0', sizeof(source));
    if (terminator == nullptr) return false;
    const auto length = static_cast<const char*>(terminator) - source;
    if (length <= 0) return false;
    destination.assign(source, static_cast<std::size_t>(length));
    return true;
}

bool read_current_state(asteroid::hardware::JointState& state, std::string& error) {
    Response response{};
    if (!asteroid::ipc::send_request(Operation::read_joint_state, {}, response,
                                     asteroid::ipc::kHardwareServiceName)) {
        error = "hardware service could not provide joint feedback";
        return false;
    }
    if (response.payload_size != sizeof(asteroid::hardware::qnx::JointStatePayload)) {
        error = "hardware service returned an invalid joint-state payload";
        return false;
    }
    asteroid::hardware::qnx::JointStatePayload payload{};
    std::memcpy(&payload, response.payload, sizeof(payload));
    if (payload.count > asteroid::hardware::qnx::kMaximumJoints) {
        error = "hardware joint count exceeds the supported schema";
        return false;
    }
    state.interface_version = payload.interface_version;
    state.sample_time_monotonic_ns = payload.sample_time_monotonic_ns;
    if (!copy_name(payload.coordinate_frame, state.coordinate_frame)) {
        error = "hardware coordinate frame is malformed";
        return false;
    }
    for (std::uint32_t index = 0; index < payload.count; ++index) {
        std::string name;
        if (!copy_name(payload.joints[index].name, name)) {
            error = "hardware joint name is malformed";
            return false;
        }
        state.joint_names.push_back(name);
        state.position_rad.push_back(payload.joints[index].position_rad);
        state.velocity_rad_per_sec.push_back(payload.joints[index].velocity_rad_per_sec);
    }
    asteroid::hardware::HardwareError invalid{};
    if (!asteroid::hardware::validate_joint_state(state, invalid)) {
        error = invalid.detail;
        return false;
    }
    return true;
}

bool read_current_gripper_state(asteroid::hardware::GripperState& state,
                                std::string& error) {
    Response response{};
    if (!asteroid::ipc::send_request(Operation::read_gripper_state, {}, response,
                                     asteroid::ipc::kHardwareServiceName)) {
        error = "hardware service could not provide gripper feedback";
        return false;
    }
    if (response.payload_size != sizeof(asteroid::hardware::qnx::GripperStatePayload)) {
        error = "hardware service returned an invalid gripper-state payload";
        return false;
    }
    asteroid::hardware::qnx::GripperStatePayload payload{};
    std::memcpy(&payload, response.payload, sizeof(payload));
    state.interface_version = payload.interface_version;
    state.sample_time_monotonic_ns = payload.sample_time_monotonic_ns;
    state.opening_meters = payload.opening_meters;
    state.effort_newtons = payload.effort_newtons;
    asteroid::hardware::HardwareError invalid{};
    if (!asteroid::hardware::validate_gripper_state(state, invalid)) {
        error = invalid.detail;
        return false;
    }
    return true;
}

bool forward_joint_command(const asteroid::safety::MotionRequest& request,
                           std::string& error) {
    asteroid::hardware::qnx::JointCommandPayload payload{};
    payload.interface_version = 1;
    payload.count = static_cast<std::uint32_t>(request.joint_names.size());
    payload.trajectory_duration_ns = request.trajectory_duration_ns;
    if (payload.count == 0 || payload.count > asteroid::hardware::qnx::kMaximumJoints) {
        error = "validated motion joint count is outside the hardware schema";
        return false;
    }
    for (std::size_t index = 0; index < request.joint_names.size(); ++index) {
        const std::string& name = request.joint_names[index];
        if (name.empty() || name.size() >= sizeof(payload.joints[index].name)) {
            error = "validated motion joint identifier is outside the hardware schema";
            return false;
        }
        std::memcpy(payload.joints[index].name, name.data(), name.size());
        payload.joints[index].position_rad = request.target_position_rad[index];
        payload.joints[index].velocity_rad_per_sec = request.target_velocity_rad_per_sec[index];
    }
    const std::string_view wire(reinterpret_cast<const char*>(&payload), sizeof(payload));
    Response response{};
    if (!asteroid::ipc::send_request(Operation::command_joint_targets, wire, response,
                                     asteroid::ipc::kHardwareServiceName)) {
        error = "hardware service rejected or could not execute the validated command";
        return false;
    }
    return true;
}

bool forward_gripper_command(const asteroid::safety::GripperRequest& request,
                             std::string& error) {
    asteroid::hardware::qnx::GripperCommandPayload payload{};
    payload.interface_version = 1;
    payload.trajectory_duration_ns = request.trajectory_duration_ns;
    payload.target_opening_meters = request.target_opening_meters;
    const std::string_view wire(reinterpret_cast<const char*>(&payload), sizeof(payload));
    Response response{};
    if (!asteroid::ipc::send_request(Operation::command_gripper, wire, response,
                                     asteroid::ipc::kHardwareServiceName)) {
        error = "hardware service rejected or could not execute the gripper command";
        return false;
    }
    return true;
}

bool parse_motion(const MotionRequestPayload& payload, asteroid::safety::MotionRequest& request) {
    if (payload.interface_version != 1 || payload.joint_count == 0 ||
        payload.joint_count > asteroid::safety::qnx::kMaximumJoints) return false;
    request.interface_version = payload.interface_version;
    request.request_id = payload.request_id;
    request.created_time_monotonic_ns = payload.created_time_monotonic_ns;
    request.trajectory_duration_ns = payload.trajectory_duration_ns;
    for (std::uint32_t index = 0; index < payload.joint_count; ++index) {
        std::string name;
        if (!copy_name(payload.joints[index].name, name)) return false;
        request.joint_names.push_back(name);
        request.target_position_rad.push_back(payload.joints[index].target_position_rad);
        request.target_velocity_rad_per_sec.push_back(payload.joints[index].target_velocity_rad_per_sec);
    }
    return true;
}

bool parse_gripper_request(const GripperRequestPayload& payload,
                           asteroid::safety::GripperRequest& request) {
    if (payload.interface_version != 1 || payload.reserved != 0) return false;
    request.interface_version = payload.interface_version;
    request.request_id = payload.request_id;
    request.created_time_monotonic_ns = payload.created_time_monotonic_ns;
    request.trajectory_duration_ns = payload.trajectory_duration_ns;
    request.target_opening_meters = payload.target_opening_meters;
    return true;
}

std::uint64_t monotonic_now_ns() {
    timespec now{};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
    return static_cast<std::uint64_t>(now.tv_sec) * 1'000'000'000ULL +
           static_cast<std::uint64_t>(now.tv_nsec);
}

Response make_response(const Request& request) {
    Response response{};
    response.protocol_version = asteroid::ipc::kProtocolVersion;
    response.status = static_cast<std::uint32_t>(Status::ok);
    response.request_id = request.request_id;
    response.service_pid = static_cast<std::uint32_t>(getpid());
    return response;
}

bool authorized_client(const _msg_info& message,
                      const asteroid::security::IdentityPolicy& identity_policy,
                      const char* permission) {
    struct _client_info client{};
    return ConnectClientInfo(message.scoid, &client, 0) == 0 &&
           client.nd == ND_LOCAL_NODE &&
           identity_policy.has_permission(client.cred.euid, permission);
}

void fail(Response& response, Status status, const std::string& detail) {
    response.status = static_cast<std::uint32_t>(status);
    const std::size_t size = detail.size() < asteroid::ipc::kPayloadCapacity
        ? detail.size() : asteroid::ipc::kPayloadCapacity;
    response.payload_size = static_cast<std::uint32_t>(size);
    std::memcpy(response.payload, detail.data(), size);
}

void set_validation_result(Response& response, const Rejection& rejection) {
    ValidationResultPayload result{};
    result.rejection_code = static_cast<std::uint32_t>(rejection.code);
    const std::size_t size = rejection.detail.size() < sizeof(result.detail)
        ? rejection.detail.size() : sizeof(result.detail) - 1;
    std::memcpy(result.detail, rejection.detail.data(), size);
    response.payload_size = sizeof(result);
    std::memcpy(response.payload, &result, sizeof(result));
}

bool parse_arguments(int argc, char** argv, const char*& policy_path,
                     const char*& profile_path,
                     const char*& identity_policy_path) {
    if (argc != 7 || std::strcmp(argv[1], "--policy") != 0 ||
        std::strcmp(argv[3], "--profile") != 0 ||
        std::strcmp(argv[5], "--identity-policy") != 0) return false;
    policy_path = argv[2];
    profile_path = argv[4];
    identity_policy_path = argv[6];
    return policy_path[0] != '\0' && profile_path[0] != '\0' &&
           identity_policy_path[0] != '\0';
}

}  // namespace

int main(int argc, char** argv) {
    const char* policy_path = nullptr;
    const char* profile_path = nullptr;
    const char* identity_policy_path = nullptr;
    if (!parse_arguments(argc, argv, policy_path, profile_path, identity_policy_path)) {
        asteroid::log(asteroid::LogLevel::error, "safety-service",
                      "usage: asteroid_safety_service --policy <path> --profile <robot-profile.json> --identity-policy <path>");
        return EXIT_FAILURE;
    }
    asteroid::security::IdentityPolicy identity_policy{};
    std::string identity_error;
    if (!identity_policy.load(identity_policy_path, identity_error)) {
        asteroid::log(asteroid::LogLevel::error, "safety-service", identity_error);
        return EXIT_FAILURE;
    }
    const auto* service_principal = identity_policy.find_uid(geteuid());
    if (service_principal == nullptr || service_principal->name != "asteroid.safety") {
        asteroid::log(asteroid::LogLevel::error, "safety-service",
                      "safety service must run as the asteroid.safety identity");
        return EXIT_FAILURE;
    }
    SafetyPolicy policy{};
    bool robot_enabled = false;
    bool emergency_stop_active = true;
    std::string error;
    if (!parse_policy(policy_path, policy, robot_enabled, emergency_stop_active, error)) {
        asteroid::log(asteroid::LogLevel::error, "safety-service", error);
        return EXIT_FAILURE;
    }
    if (!validate_profile_policy(profile_path, policy, error)) {
        asteroid::log(asteroid::LogLevel::error, "safety-service", error);
        return EXIT_FAILURE;
    }
    name_attach_t* attachment = name_attach(nullptr, asteroid::ipc::kSafetyServiceName, 0);
    if (attachment == nullptr) {
        asteroid::log(asteroid::LogLevel::error, "safety-service", "name_attach failed");
        return EXIT_FAILURE;
    }
    asteroid::log(asteroid::LogLevel::info, "safety-service", "registered asteroid-safety");

    bool running = true;
    while (running) {
        ReceiveBuffer received{};
        _msg_info info{};
        const rcvid_t receive_id = MsgReceive(attachment->chid, &received, sizeof(received), &info);
        if (receive_id == -1) {
            if (errno == EINTR) continue;
            name_detach(attachment, 0);
            return EXIT_FAILURE;
        }
        if (receive_id == 0) {
            if (received.pulse.code == _PULSE_CODE_DISCONNECT) ConnectDetach(received.pulse.scoid);
            continue;
        }
        const Request& request = received.request;
        Response response = make_response(request);
        if (info.msglen != sizeof(request) || request.payload_size > sizeof(request.payload)) {
            fail(response, Status::invalid_message, "request envelope is invalid");
        } else if (request.protocol_version != asteroid::ipc::kProtocolVersion) {
            fail(response, Status::unsupported_version, "unsupported protocol version");
        } else if (request.operation == static_cast<std::uint32_t>(Operation::health)) {
            constexpr char healthy[] = "healthy";
            response.payload_size = sizeof(healthy) - 1;
            std::memcpy(response.payload, healthy, sizeof(healthy) - 1);
        } else if (request.operation == static_cast<std::uint32_t>(Operation::shutdown)) {
            if (!authorized_client(info, identity_policy, "service.manage")) {
                fail(response, Status::unauthorized, "caller credentials are not authorized to stop safety service");
            } else {
                constexpr char stopping[] = "stopping";
                response.payload_size = sizeof(stopping) - 1;
                std::memcpy(response.payload, stopping, sizeof(stopping) - 1);
                running = false;
            }
        } else if (request.operation == static_cast<std::uint32_t>(Operation::validate_motion)) {
            if (request.payload_size != sizeof(MotionRequestPayload)) {
                fail(response, Status::invalid_message, "motion request payload size is invalid");
            } else {
                const bool authorized = authorized_client(info, identity_policy, "motion.request");
                MotionRequestPayload wire{};
                std::memcpy(&wire, request.payload, sizeof(wire));
                asteroid::safety::MotionRequest motion{};
                if (!parse_motion(wire, motion)) {
                    Rejection invalid{asteroid::safety::RejectionCode::invalid_request,
                                      "motion request schema or identifier is invalid"};
                    set_validation_result(response, invalid);
                } else {
                    asteroid::hardware::JointState state{};
                    Rejection rejection{};
                    if (!authorized) {
                        rejection = {asteroid::safety::RejectionCode::unauthorized,
                                     "caller credentials are not authorized for motion"};
                    } else if (!read_current_state(state, error)) {
                        fail(response, Status::service_unavailable, error);
                    } else {
                        asteroid::safety::SafetyContext context{};
                        context.now_monotonic_ns = monotonic_now_ns();
                        context.motion_request_authorized = true;
                        context.emergency_stop_active = emergency_stop_active;
                        context.robot_enabled = robot_enabled;
                        rejection = asteroid::safety::validate_motion_request(
                            policy, state, motion, context);
                        if (!rejection && !forward_joint_command(motion, error)) {
                            fail(response, Status::service_unavailable, error);
                        }
                    }
                    if (response.status == static_cast<std::uint32_t>(Status::ok)) {
                        set_validation_result(response, rejection);
                    }
                }
            }
        } else if (request.operation == static_cast<std::uint32_t>(Operation::validate_gripper)) {
            if (request.payload_size != sizeof(GripperRequestPayload)) {
                fail(response, Status::invalid_message,
                     "gripper request payload size is invalid");
            } else {
                const bool authorized = authorized_client(info, identity_policy, "motion.request");
                GripperRequestPayload wire{};
                std::memcpy(&wire, request.payload, sizeof(wire));
                asteroid::safety::GripperRequest gripper_request{};
                Rejection rejection{};
                if (!parse_gripper_request(wire, gripper_request)) {
                    rejection = {asteroid::safety::RejectionCode::invalid_request,
                                 "gripper request schema is invalid"};
                } else if (!authorized) {
                    rejection = {asteroid::safety::RejectionCode::unauthorized,
                                 "caller credentials are not authorized for gripper motion"};
                } else {
                    asteroid::hardware::GripperState state{};
                    if (!read_current_gripper_state(state, error)) {
                        fail(response, Status::service_unavailable, error);
                    } else {
                        asteroid::safety::SafetyContext context{};
                        context.now_monotonic_ns = monotonic_now_ns();
                        context.motion_request_authorized = true;
                        context.emergency_stop_active = emergency_stop_active;
                        context.robot_enabled = robot_enabled;
                        rejection = asteroid::safety::validate_gripper_request(
                            policy, state, gripper_request, context);
                        if (!rejection && !forward_gripper_command(gripper_request, error)) {
                            fail(response, Status::service_unavailable, error);
                        }
                    }
                }
                if (response.status == static_cast<std::uint32_t>(Status::ok)) {
                    set_validation_result(response, rejection);
                }
            }
        } else {
            fail(response, Status::unsupported_operation, "unsupported safety operation");
        }
        if (MsgReply(receive_id, EOK, &response, sizeof(response)) == -1) {
            asteroid::log(asteroid::LogLevel::warning, "safety-service", "MsgReply failed");
        }
    }
    name_detach(attachment, 0);
    asteroid::log(asteroid::LogLevel::info, "safety-service", "stopped");
    return EXIT_SUCCESS;
}
