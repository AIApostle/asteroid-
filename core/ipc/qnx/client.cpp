#include "asteroid/ipc/qnx_client.hpp"

#include "asteroid/log.hpp"

#include <cstdlib>
#include <cstring>
#include <string_view>

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        asteroid::log(asteroid::LogLevel::error, "ipc-client",
                      "usage: asteroid_ipc_client <ping|health|shutdown|invalid-operation> [message]");
        return EXIT_FAILURE;
    }

    asteroid::ipc::Operation operation{};
    if (std::strcmp(argv[1], "ping") == 0) {
        operation = asteroid::ipc::Operation::ping;
    } else if (std::strcmp(argv[1], "health") == 0) {
        operation = asteroid::ipc::Operation::health;
    } else if (std::strcmp(argv[1], "shutdown") == 0) {
        operation = asteroid::ipc::Operation::shutdown;
    } else if (std::strcmp(argv[1], "invalid-operation") == 0) {
        operation = static_cast<asteroid::ipc::Operation>(0);
    } else {
        asteroid::log(asteroid::LogLevel::error, "ipc-client", "unknown operation");
        return EXIT_FAILURE;
    }

    const std::string_view payload = argc == 3 ? std::string_view(argv[2]) : std::string_view{};
    asteroid::ipc::Response response{};
    if (!asteroid::ipc::send_request(operation, payload, response)) {
        return EXIT_FAILURE;
    }

    asteroid::log(asteroid::LogLevel::info, "ipc-client",
                  std::string_view(response.payload, response.payload_size));
    return EXIT_SUCCESS;
}
