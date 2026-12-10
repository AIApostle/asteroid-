#include "mujoco_tcp_adapter.hpp"
#include "asteroid/hardware/qnx_payloads.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <utility>
#include <initializer_list>

namespace asteroid::hardware {
namespace {

constexpr std::uint16_t kProtocolVersion = 1;
constexpr std::uint16_t kResponseBit = 0x8000;
constexpr std::uint16_t kGetCapabilities = 1;
constexpr std::uint16_t kReadJointState = 2;
constexpr std::uint16_t kReadGripperState = 3;
constexpr std::uint16_t kCommandJointTargets = 4;
constexpr std::uint16_t kCommandGripper = 5;
constexpr std::uint16_t kReadCameraFrame = 6;
constexpr std::uint32_t kMaximumPayload = 4 * 1024 * 1024;
constexpr std::size_t kHeaderSize = 12;
constexpr std::size_t kNameSize = 32;
constexpr std::size_t kJointRecordSize = kNameSize + 16;

HardwareError make_error(HardwareErrorCode code, const char* detail) {
    return {code, detail};
}

std::uint16_t read_u16(const std::uint8_t* bytes) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(bytes[0]) << 8) | bytes[1]);
}

std::uint32_t read_u32(const std::uint8_t* bytes) {
    return (static_cast<std::uint32_t>(bytes[0]) << 24) |
           (static_cast<std::uint32_t>(bytes[1]) << 16) |
           (static_cast<std::uint32_t>(bytes[2]) << 8) |
           static_cast<std::uint32_t>(bytes[3]);
}

void write_u16(std::uint8_t* bytes, std::uint16_t value) {
    bytes[0] = static_cast<std::uint8_t>((value >> 8) & 0xff);
    bytes[1] = static_cast<std::uint8_t>(value & 0xff);
}

void write_u32(std::uint8_t* bytes, std::uint32_t value) {
    bytes[0] = static_cast<std::uint8_t>((value >> 24) & 0xff);
    bytes[1] = static_cast<std::uint8_t>((value >> 16) & 0xff);
    bytes[2] = static_cast<std::uint8_t>((value >> 8) & 0xff);
    bytes[3] = static_cast<std::uint8_t>(value & 0xff);
}

double read_f64(const std::uint8_t* bytes) {
    std::uint64_t bits = 0;
    for (unsigned index = 0; index < 8; ++index) {
        bits = (bits << 8) | bytes[index];
    }
    double value = 0.0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

bool read_name(const std::uint8_t* bytes, std::string& value) {
    std::size_t length = 0;
    while (length < kNameSize && bytes[length] != 0) {
        const std::uint8_t ch = bytes[length];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-')) {
            return false;
        }
        ++length;
    }
    if (length == 0 || length == kNameSize) {
        return false;
    }
    for (std::size_t index = length; index < kNameSize; ++index) {
        if (bytes[index] != 0) {
            return false;
        }
    }
    value.assign(reinterpret_cast<const char*>(bytes), length);
    return true;
}

bool send_all(int fd, const std::uint8_t* bytes, std::size_t size) {
    std::size_t sent = 0;
    while (sent < size) {
        const ssize_t result = send(fd, bytes + sent, size - sent, MSG_NOSIGNAL);
        if (result == -1 && errno == EINTR) {
            continue;
        }
        if (result <= 0) {
            return false;
        }
        sent += static_cast<std::size_t>(result);
    }
    return true;
}

bool receive_exact(int fd, std::uint8_t* bytes, std::size_t size) {
    std::size_t received = 0;
    while (received < size) {
        const ssize_t result = recv(fd, bytes + received, size - received, 0);
        if (result == -1 && errno == EINTR) {
            continue;
        }
        if (result <= 0) {
            return false;
        }
        received += static_cast<std::size_t>(result);
    }
    return true;
}

bool connect_with_timeout(int fd, const sockaddr* address, socklen_t address_size) {
    const int original_flags = fcntl(fd, F_GETFL, 0);
    if (original_flags == -1 || fcntl(fd, F_SETFL, original_flags | O_NONBLOCK) == -1) {
        return false;
    }

    const int result = ::connect(fd, address, address_size);
    if (result == 0) {
        fcntl(fd, F_SETFL, original_flags);
        return true;
    }
    if (errno != EINPROGRESS && errno != EWOULDBLOCK) {
        fcntl(fd, F_SETFL, original_flags);
        return false;
    }

    struct pollfd descriptor{fd, POLLOUT, 0};
    const int poll_result = poll(&descriptor, 1, 2000);
    int socket_error = 0;
    socklen_t error_size = sizeof(socket_error);
    const bool connected = poll_result > 0 &&
                           getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &error_size) == 0 &&
                           socket_error == 0;
    fcntl(fd, F_SETFL, original_flags);
    return connected;
}

std::uint64_t monotonic_now_ns() {
    timespec now{};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return 0;
    }
    return static_cast<std::uint64_t>(now.tv_sec) * 1'000'000'000ULL +
           static_cast<std::uint64_t>(now.tv_nsec);
}

}  // namespace

MujocoTcpAdapter::MujocoTcpAdapter(int socket_fd) : socket_fd_(socket_fd) {}

MujocoTcpAdapter::~MujocoTcpAdapter() {
    if (socket_fd_ >= 0) {
        close(socket_fd_);
    }
}

std::unique_ptr<MujocoTcpAdapter> MujocoTcpAdapter::connect(
    const std::string& host, std::uint16_t port, HardwareError& error) {
    if (host.empty() || port == 0) {
        error = make_error(HardwareErrorCode::unavailable, "simulator host or port is invalid");
        return nullptr;
    }

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    const std::string service = std::to_string(port);
    addrinfo* addresses = nullptr;
    if (getaddrinfo(host.c_str(), service.c_str(), &hints, &addresses) != 0) {
        error = make_error(HardwareErrorCode::unavailable, "simulator host could not be resolved");
        return nullptr;
    }

    int connected_fd = -1;
    for (addrinfo* address = addresses; address != nullptr; address = address->ai_next) {
        const int fd = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (fd < 0) {
            continue;
        }
#ifdef SO_NOSIGPIPE
        int no_sigpipe = 1;
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &no_sigpipe, sizeof(no_sigpipe));
#endif
        if (connect_with_timeout(fd, address->ai_addr,
                                 static_cast<socklen_t>(address->ai_addrlen))) {
            connected_fd = fd;
            break;
        }
        close(fd);
    }
    freeaddrinfo(addresses);

    if (connected_fd < 0) {
        error = make_error(HardwareErrorCode::unavailable, "could not connect to MuJoCo bridge");
        return nullptr;
    }

    const timeval timeout{2, 0};
    setsockopt(connected_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(connected_fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

    auto adapter = std::unique_ptr<MujocoTcpAdapter>(new MujocoTcpAdapter(connected_fd));
    if (!adapter->load_capabilities(error)) {
        return nullptr;
    }
    error = {};
    return adapter;
}

const CapabilitySet& MujocoTcpAdapter::capabilities() const {
    return capabilities_;
}

bool MujocoTcpAdapter::request(std::uint16_t message_type,
                               std::vector<std::uint8_t>& body,
                               HardwareError& error,
                               const std::vector<std::uint8_t>& request_payload) {
    std::uint8_t header[kHeaderSize]{};
    header[0] = 'A';
    header[1] = 'S';
    header[2] = 'T';
    header[3] = 'R';
    write_u16(header + 4, kProtocolVersion);
    write_u16(header + 6, message_type);
    write_u32(header + 8, static_cast<std::uint32_t>(request_payload.size()));
    if (!send_all(socket_fd_, header, sizeof(header)) ||
        (!request_payload.empty() &&
         !send_all(socket_fd_, request_payload.data(), request_payload.size()))) {
        error = make_error(HardwareErrorCode::unavailable, "simulator request send failed");
        return false;
    }

    std::uint8_t response_header[kHeaderSize]{};
    if (!receive_exact(socket_fd_, response_header, sizeof(response_header))) {
        error = make_error(HardwareErrorCode::unavailable, "simulator response header unavailable");
        return false;
    }
    const std::uint16_t response_version = read_u16(response_header + 4);
    const std::uint16_t response_type = read_u16(response_header + 6);
    const std::uint32_t payload_size = read_u32(response_header + 8);
    if (std::memcmp(response_header, "ASTR", 4) != 0 || response_version != kProtocolVersion ||
        response_type != static_cast<std::uint16_t>(message_type | kResponseBit) ||
        payload_size < 2 || payload_size > kMaximumPayload) {
        error = make_error(HardwareErrorCode::malformed_state, "simulator response header is invalid");
        return false;
    }

    std::vector<std::uint8_t> payload(payload_size);
    if (!receive_exact(socket_fd_, payload.data(), payload.size())) {
        error = make_error(HardwareErrorCode::unavailable, "simulator response body unavailable");
        return false;
    }
    const std::uint16_t status = read_u16(payload.data());
    if (status != 0) {
        error = make_error(HardwareErrorCode::hardware_fault, "simulator rejected request");
        return false;
    }
    body.assign(payload.begin() + 2, payload.end());
    return true;
}

bool MujocoTcpAdapter::load_capabilities(HardwareError& error) {
    std::vector<std::uint8_t> body;
    if (!request(kGetCapabilities, body, error)) {
        return false;
    }
    if (body.size() < 4) {
        error = make_error(HardwareErrorCode::malformed_state, "simulator capability payload is truncated");
        return false;
    }

    const std::uint16_t schema = read_u16(body.data());
    const std::uint16_t count = read_u16(body.data() + 2);
    const std::size_t expected_size = 4 + static_cast<std::size_t>(count) * (kNameSize + 2);
    if (schema != kCapabilitySchemaVersion || count > 16 || body.size() != expected_size) {
        error = make_error(HardwareErrorCode::malformed_state, "simulator capability schema is invalid");
        return false;
    }

    capabilities_.schema_version = schema;
    std::size_t offset = 4;
    for (std::uint16_t index = 0; index < count; ++index) {
        Capability capability{};
        if (!read_name(body.data() + offset, capability.id)) {
            error = make_error(HardwareErrorCode::malformed_state, "simulator capability id is invalid");
            return false;
        }
        capability.interface_version = read_u16(body.data() + offset + kNameSize);
        if (capability.interface_version == 0) {
            error = make_error(HardwareErrorCode::malformed_state, "simulator capability version is invalid");
            return false;
        }
        capabilities_.provided.push_back(capability);
        offset += kNameSize + 2;
    }

    if (!validate_capabilities(capabilities_, error)) {
        return false;
    }
    if (!capabilities_.supports({kJointStateCapability, 1}) ||
        !capabilities_.supports({kMotionRequestCapability, 1})) {
        error = make_error(HardwareErrorCode::unsupported_capability,
                           "simulator must advertise joint_state_feedback@1 and motion.request@1");
        return false;
    }
    if (capabilities_.supports({kGripperCommandCapability, 1}) &&
        !capabilities_.supports({kGripperCapability, 1})) {
        error = make_error(HardwareErrorCode::unsupported_capability,
                           "simulator advertises gripper.command@1 without gripper@1");
        return false;
    }
    return true;
}

HardwareError MujocoTcpAdapter::read_joint_state(JointState& state) {
    std::vector<std::uint8_t> body;
    HardwareError error{};
    if (!request(kReadJointState, body, error)) {
        return error;
    }
    if (body.size() < kNameSize + 2) {
        return make_error(HardwareErrorCode::malformed_state, "simulator joint state is truncated");
    }

    JointState received{};
    if (!read_name(body.data(), received.coordinate_frame)) {
        return make_error(HardwareErrorCode::malformed_state, "simulator coordinate frame is invalid");
    }
    const std::uint16_t count = read_u16(body.data() + kNameSize);
    const std::size_t expected_size = kNameSize + 2 + static_cast<std::size_t>(count) * kJointRecordSize;
    if (count == 0 || count > qnx::kMaximumJoints || body.size() != expected_size) {
        return make_error(HardwareErrorCode::malformed_state, "simulator joint state size is invalid");
    }

    std::size_t offset = kNameSize + 2;
    for (std::uint16_t index = 0; index < count; ++index) {
        std::string name;
        if (!read_name(body.data() + offset, name)) {
            return make_error(HardwareErrorCode::malformed_state, "simulator joint name is invalid");
        }
        const double position = read_f64(body.data() + offset + kNameSize);
        const double velocity = read_f64(body.data() + offset + kNameSize + 8);
        received.joint_names.push_back(name);
        received.position_rad.push_back(position);
        received.velocity_rad_per_sec.push_back(velocity);
        offset += kJointRecordSize;
    }
    received.sample_time_monotonic_ns = monotonic_now_ns();
    if (!validate_joint_state(received, error)) {
        return error;
    }
    state = std::move(received);
    return {};
}

HardwareError MujocoTcpAdapter::read_gripper_state(GripperState& state) {
    if (!capabilities_.supports({kGripperCapability, 1})) {
        return make_error(HardwareErrorCode::unsupported_capability,
                          "simulator does not provide gripper@1");
    }
    std::vector<std::uint8_t> body;
    HardwareError error{};
    if (!request(kReadGripperState, body, error)) {
        return error;
    }
    if (body.size() != 16) {
        return make_error(HardwareErrorCode::malformed_state, "simulator gripper state size is invalid");
    }

    GripperState received{};
    received.sample_time_monotonic_ns = monotonic_now_ns();
    received.opening_meters = read_f64(body.data());
    received.effort_newtons = read_f64(body.data() + 8);
    if (!validate_gripper_state(received, error)) {
        return error;
    }
    state = received;
    return {};
}

HardwareError MujocoTcpAdapter::read_camera_frame(CameraFrame& frame) {
    if (!capabilities_.supports({kCameraFrameCapability, 1})) {
        return make_error(HardwareErrorCode::unsupported_capability,
                          "simulator does not provide camera.frame@1");
    }
    std::vector<std::uint8_t> body;
    HardwareError error{};
    if (!request(kReadCameraFrame, body, error)) {
        return error;
    }
    constexpr std::size_t header_size = kNameSize + 4;
    if (body.size() <= header_size ||
        body.size() > static_cast<std::size_t>(kMaximumPayload) ||
        read_u32(body.data() + kNameSize) != body.size() - header_size) {
        return make_error(HardwareErrorCode::malformed_state,
                          "simulator camera frame size is invalid");
    }
    std::string camera_id;
    if (!read_name(body.data(), camera_id)) {
        return make_error(HardwareErrorCode::malformed_state,
                          "simulator camera identifier is invalid");
    }
    constexpr std::uint8_t png_signature[] = {
        0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a
    };
    if (body.size() < header_size + sizeof(png_signature) ||
        std::memcmp(body.data() + header_size, png_signature, sizeof(png_signature)) != 0) {
        return make_error(HardwareErrorCode::malformed_state,
                          "simulator camera frame is not a PNG image");
    }
    CameraFrame received{};
    received.sample_time_monotonic_ns = monotonic_now_ns();
    received.camera_id = std::move(camera_id);
    received.media_type = "image/png";
    received.data.assign(body.begin() + static_cast<std::ptrdiff_t>(header_size),
                        body.end());
    frame = std::move(received);
    return {};
}

HardwareError MujocoTcpAdapter::command_joint_targets(const JointCommand& command) {
    if (command.interface_version != 1 || command.trajectory_duration_ns == 0 ||
        command.trajectory_duration_ns > 60'000'000'000ULL ||
        command.joint_names.empty() || command.joint_names.size() > qnx::kMaximumJoints ||
        command.joint_names.size() != command.target_position_rad.size() ||
        command.joint_names.size() != command.target_velocity_rad_per_sec.size()) {
        return make_error(HardwareErrorCode::malformed_state, "joint command metadata is invalid");
    }
    std::vector<std::uint8_t> payload;
    payload.reserve(10 + command.joint_names.size() * (kNameSize + 16));
    const std::uint64_t duration = command.trajectory_duration_ns;
    for (int shift = 56; shift >= 0; shift -= 8) {
        payload.push_back(static_cast<std::uint8_t>((duration >> shift) & 0xff));
    }
    const auto count = static_cast<std::uint16_t>(command.joint_names.size());
    payload.push_back(static_cast<std::uint8_t>((count >> 8) & 0xff));
    payload.push_back(static_cast<std::uint8_t>(count & 0xff));
    for (std::size_t index = 0; index < command.joint_names.size(); ++index) {
        const std::string& name = command.joint_names[index];
        if (name.empty() || name.size() >= kNameSize ||
            !std::isfinite(command.target_position_rad[index]) ||
            !std::isfinite(command.target_velocity_rad_per_sec[index])) {
            return make_error(HardwareErrorCode::malformed_state, "joint command target is invalid");
        }
        const std::size_t start = payload.size();
        payload.resize(start + kNameSize, 0);
        std::memcpy(payload.data() + start, name.data(), name.size());
        for (const double value : {command.target_position_rad[index],
                                   command.target_velocity_rad_per_sec[index]}) {
            std::uint64_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            for (int shift = 56; shift >= 0; shift -= 8) {
                payload.push_back(static_cast<std::uint8_t>((bits >> shift) & 0xff));
            }
        }
    }
    std::vector<std::uint8_t> response;
    HardwareError error{};
    if (!request(kCommandJointTargets, response, error, payload)) return error;
    if (!response.empty()) {
        return make_error(HardwareErrorCode::malformed_state, "joint command response is not empty");
    }
    return {};
}

HardwareError MujocoTcpAdapter::command_gripper(const GripperCommand& command) {
    if (!capabilities_.supports({kGripperCommandCapability, 1})) {
        return make_error(HardwareErrorCode::unsupported_capability,
                          "simulator does not provide gripper.command@1");
    }
    HardwareError invalid{};
    if (!validate_gripper_command(command, invalid)) return invalid;

    std::vector<std::uint8_t> payload;
    payload.reserve(16);
    for (int shift = 56; shift >= 0; shift -= 8) {
        payload.push_back(static_cast<std::uint8_t>(
            (command.trajectory_duration_ns >> shift) & 0xff));
    }
    std::uint64_t bits = 0;
    std::memcpy(&bits, &command.target_opening_meters, sizeof(bits));
    for (int shift = 56; shift >= 0; shift -= 8) {
        payload.push_back(static_cast<std::uint8_t>((bits >> shift) & 0xff));
    }
    std::vector<std::uint8_t> response;
    HardwareError error{};
    if (!request(kCommandGripper, response, error, payload)) return error;
    if (!response.empty()) {
        return make_error(HardwareErrorCode::malformed_state,
                          "gripper command response is not empty");
    }
    return {};
}

}  // namespace asteroid::hardware
