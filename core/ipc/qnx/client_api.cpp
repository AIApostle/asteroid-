#include "asteroid/ipc/qnx_client.hpp"

#include "asteroid/log.hpp"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

namespace asteroid::ipc {
namespace {

constexpr _Uint64t kTimeoutNanoseconds = 2'000'000'000ULL;

}  // namespace

bool service_available(const char* service_name) {
    if (service_name == nullptr || *service_name == '\0') {
        return false;
    }
    const int connection = name_open(service_name, 0);
    if (connection == -1) {
        return false;
    }
    name_close(connection);
    return true;
}

bool send_request(Operation operation, std::string_view payload, Response& response,
                  const char* service_name) {
    if (payload.size() > kPayloadCapacity) {
        log(LogLevel::error, "ipc-client", "request payload exceeds protocol capacity");
        return false;
    }

    if (service_name == nullptr || *service_name == '\0') {
        log(LogLevel::error, "ipc-client", "service name is invalid");
        return false;
    }
    const int connection = name_open(service_name, 0);
    if (connection == -1) {
        log(LogLevel::error, "ipc-client", "service is unavailable");
        return false;
    }

    Request request{};
    request.protocol_version = kProtocolVersion;
    request.operation = static_cast<std::uint32_t>(operation);
    request.payload_size = static_cast<std::uint32_t>(payload.size());
    request.request_id = static_cast<std::uint32_t>(getpid());
    if (!payload.empty()) {
        std::memcpy(request.payload, payload.data(), payload.size());
    }

    const _Uint64t timeout = kTimeoutNanoseconds;
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY,
                     nullptr, &timeout, nullptr) == -1) {
        name_close(connection);
        log(LogLevel::error, "ipc-client", "TimerTimeout failed");
        return false;
    }

    const long result = MsgSend(connection, &request, sizeof(request), &response, sizeof(response));
    name_close(connection);
    if (result == -1) {
        log(LogLevel::error, "ipc-client", "MsgSend failed or timed out");
        return false;
    }
    if (response.protocol_version != kProtocolVersion ||
        response.request_id != request.request_id ||
        response.service_pid == 0 ||
        response.payload_size > kPayloadCapacity) {
        log(LogLevel::error, "ipc-client", "malformed response");
        return false;
    }
    if (response.status != static_cast<std::uint32_t>(Status::ok)) {
        log(LogLevel::error, "ipc-client",
            std::string_view(response.payload, response.payload_size));
        return false;
    }
    return true;
}

}  // namespace asteroid::ipc
