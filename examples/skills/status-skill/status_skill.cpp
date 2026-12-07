#include "asteroid/ipc/protocol.hpp"
#include "asteroid/log.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <unistd.h>

namespace {

union ReceiveBuffer { asteroid::ipc::Request request; _pulse pulse; };

}  // namespace

int main(int argc, char** argv) {
    char* end = nullptr;
    const unsigned long manager_uid_value = argc == 3 ? std::strtoul(argv[2], &end, 10) : 0;
    if (argc != 3 || argv[1][0] == '\0' || end == argv[2] || *end != '\0' ||
        manager_uid_value > static_cast<unsigned long>(std::numeric_limits<uid_t>::max())) {
        asteroid::log(asteroid::LogLevel::error, "status-skill",
                      "expected service name and trusted manager UID arguments");
        return EXIT_FAILURE;
    }
    const uid_t manager_uid = static_cast<uid_t>(manager_uid_value);
    name_attach_t* attachment = name_attach(nullptr, argv[1], 0);
    if (attachment == nullptr) {
        asteroid::log(asteroid::LogLevel::error, "status-skill", "name_attach failed");
        return EXIT_FAILURE;
    }
    asteroid::log(asteroid::LogLevel::info, "status-skill", "skill endpoint registered");
    bool running = true;
    while (running) {
        ReceiveBuffer received{};
        _msg_info info{};
        const rcvid_t rcvid = MsgReceive(attachment->chid, &received, sizeof(received), &info);
        if (rcvid == -1) {
            if (errno == EINTR) continue;
            name_detach(attachment, 0);
            return EXIT_FAILURE;
        }
        if (rcvid == 0) {
            if (received.pulse.code == _PULSE_CODE_DISCONNECT) ConnectDetach(received.pulse.scoid);
            continue;
        }
        const auto& request = received.request;
        asteroid::ipc::Response response{};
        response.protocol_version = asteroid::ipc::kProtocolVersion;
        response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::ok);
        response.request_id = request.request_id;
        response.service_pid = static_cast<std::uint32_t>(getpid());
        if (info.msglen != sizeof(request) || request.payload_size != 0) {
            response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::invalid_message);
        } else if (request.protocol_version != asteroid::ipc::kProtocolVersion) {
            response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::unsupported_version);
        } else if (request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::health)) {
            constexpr char healthy[] = "healthy";
            response.payload_size = sizeof(healthy) - 1;
            std::memcpy(response.payload, healthy, sizeof(healthy) - 1);
        } else if (request.operation == static_cast<std::uint32_t>(asteroid::ipc::Operation::shutdown)) {
            struct _client_info client{};
            if (ConnectClientInfo(info.scoid, &client, 0) != 0 ||
                client.nd != ND_LOCAL_NODE || client.cred.euid != manager_uid) {
                response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::unauthorized);
            } else {
                constexpr char stopping[] = "stopping";
                response.payload_size = sizeof(stopping) - 1;
                std::memcpy(response.payload, stopping, sizeof(stopping) - 1);
                running = false;
            }
        } else {
            response.status = static_cast<std::uint32_t>(asteroid::ipc::Status::unsupported_operation);
        }
        if (MsgReply(rcvid, EOK, &response, sizeof(response)) == -1) {
            asteroid::log(asteroid::LogLevel::warning, "status-skill", "MsgReply failed");
        }
    }
    name_detach(attachment, 0);
    asteroid::log(asteroid::LogLevel::info, "status-skill", "stopped");
    return EXIT_SUCCESS;
}
