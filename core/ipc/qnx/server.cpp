#include "asteroid/ipc/protocol.hpp"
#include "asteroid/log.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <unistd.h>
#include <unistd.h>

namespace {

using asteroid::ipc::Operation;
using asteroid::ipc::Request;
using asteroid::ipc::Response;
using asteroid::ipc::Status;

union ReceiveBuffer {
    Request request;
    _pulse pulse;
};

Response make_response(const Request& request, Status status, const char* text) {
    Response response{};
    response.protocol_version = asteroid::ipc::kProtocolVersion;
    response.status = static_cast<std::uint32_t>(status);
    response.request_id = request.request_id;
    response.service_pid = static_cast<std::uint32_t>(getpid());
    if (text != nullptr) {
        const std::size_t length = std::min<std::size_t>(
            std::strlen(text), asteroid::ipc::kPayloadCapacity);
        response.payload_size = static_cast<std::uint32_t>(length);
        std::memcpy(response.payload, text, length);
    }
    return response;
}

}  // namespace

int main() {
    name_attach_t* attachment = name_attach(nullptr, asteroid::ipc::kServiceName, 0);
    if (attachment == nullptr) {
        asteroid::log(asteroid::LogLevel::error, "ipc-server", "name_attach failed");
        return EXIT_FAILURE;
    }

    asteroid::log(asteroid::LogLevel::info, "ipc-server", "registered asteroid-ipc");

    bool running = true;
    while (running) {
        ReceiveBuffer received{};
        _msg_info info{};
        const rcvid_t receive_id = MsgReceive(attachment->chid, &received, sizeof(received), &info);
        if (receive_id == -1) {
            if (errno == EINTR) {
                continue;
            }
            asteroid::log(asteroid::LogLevel::error, "ipc-server", "MsgReceive failed");
            name_detach(attachment, 0);
            return EXIT_FAILURE;
        }
        if (receive_id == 0) {
            if (received.pulse.code == _PULSE_CODE_DISCONNECT) {
                ConnectDetach(received.pulse.scoid);
            }
            continue;
        }

        const Request& request = received.request;

        Response response{};
        if (info.msglen != sizeof(request)) {
            response = make_response(request, Status::invalid_message, "unexpected request size");
        } else if (request.protocol_version != asteroid::ipc::kProtocolVersion) {
            response = make_response(request, Status::unsupported_version, "unsupported protocol version");
        } else if (request.payload_size > asteroid::ipc::kPayloadCapacity) {
            response = make_response(request, Status::invalid_message, "payload is too large");
        } else if (request.operation == static_cast<std::uint32_t>(Operation::ping)) {
            response = make_response(request, Status::ok, "pong");
            asteroid::log(asteroid::LogLevel::info, "ipc-server", "replied to ping");
        } else if (request.operation == static_cast<std::uint32_t>(Operation::shutdown)) {
            response = make_response(request, Status::ok, "stopping");
            running = false;
        } else if (request.operation == static_cast<std::uint32_t>(Operation::health)) {
            response = make_response(request, Status::ok, "healthy");
        } else {
            response = make_response(request, Status::unsupported_operation, "unsupported operation");
        }

        if (MsgReply(receive_id, EOK, &response, sizeof(response)) == -1) {
            asteroid::log(asteroid::LogLevel::warning, "ipc-server", "MsgReply failed");
        }
    }

    name_detach(attachment, 0);
    asteroid::log(asteroid::LogLevel::info, "ipc-server", "stopped");
    return EXIT_SUCCESS;
}
