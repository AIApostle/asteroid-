#include "asteroid/ipc/qnx_client.hpp"
#include "asteroid/log.hpp"
#include "asteroid/security/identity_policy.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <iostream>
#include <poll.h>
#include <spawn.h>
#include <memory>
#include <string>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;

namespace {

constexpr auto kStartupTimeout = std::chrono::seconds(5);
constexpr auto kHealthCheckInterval = std::chrono::seconds(5);
constexpr auto kGracefulShutdownTimeout = std::chrono::seconds(3);
constexpr auto kForcedShutdownTimeout = std::chrono::seconds(1);
volatile std::sig_atomic_t stop_requested = 0;

void request_stop(int) {
    stop_requested = 1;
}

void pause_for_poll() {
    const timespec delay{0, 100'000'000};
    nanosleep(&delay, nullptr);
}

bool child_exited(pid_t child, int& status) {
    const pid_t result = waitpid(child, &status, WNOHANG);
    if (result == 0) {
        return false;
    }
    if (result == child) {
        return true;
    }
    return errno != EINTR;
}

bool wait_for_service(pid_t child, int& child_status, const char* service_name) {
    const auto deadline = std::chrono::steady_clock::now() + kStartupTimeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (child_exited(child, child_status)) {
            asteroid::log(asteroid::LogLevel::error, "supervisor", "service exited during startup");
            return false;
        }
        if (asteroid::ipc::service_available(service_name)) {
            asteroid::ipc::Response response{};
            if (asteroid::ipc::send_request(asteroid::ipc::Operation::health, "", response,
                                            service_name) &&
                response.service_pid == static_cast<std::uint32_t>(child)) {
                return true;
            }
        }
        pause_for_poll();
    }
    asteroid::log(asteroid::LogLevel::error, "supervisor", "service startup timed out");
    return false;
}

void stop_child_after_start_failure(pid_t child) {
    int child_status = 0;
    if (kill(child, SIGTERM) == -1 && errno != ESRCH) {
        asteroid::log(asteroid::LogLevel::error, "supervisor",
                      "could not send SIGTERM to failed service");
    }
    const auto deadline = std::chrono::steady_clock::now() + kForcedShutdownTimeout;
    while (std::chrono::steady_clock::now() < deadline) {
        const pid_t result = waitpid(child, &child_status, WNOHANG);
        if (result == child || (result == -1 && errno == ECHILD)) return;
        if (result == -1 && errno != EINTR) break;
        pause_for_poll();
    }
    if (kill(child, SIGKILL) == -1 && errno != ESRCH) {
        asteroid::log(asteroid::LogLevel::error, "supervisor",
                      "could not send SIGKILL to failed service");
    }
    while (true) {
        const pid_t result = waitpid(child, &child_status, 0);
        if (result == child || (result == -1 && errno == ECHILD)) return;
        if (result == -1 && errno != EINTR) {
            asteroid::log(asteroid::LogLevel::error, "supervisor",
                          "failed to reap service after startup failure");
            return;
        }
    }
}

bool wait_for_exit(pid_t child, int& status, std::chrono::seconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (child_exited(child, status)) return true;
        pause_for_poll();
    }
    return child_exited(child, status);
}

bool stop_child(pid_t child, const char* service_name, int& status) {
    asteroid::ipc::Response response{};
    if (asteroid::ipc::send_request(asteroid::ipc::Operation::shutdown, "", response,
                                    service_name)) {
        if (wait_for_exit(child, status, kGracefulShutdownTimeout)) return true;
    } else {
        asteroid::log(asteroid::LogLevel::warning, "supervisor",
                      "graceful shutdown request failed; stopping service process");
        if (child_exited(child, status)) return true;
    }

    asteroid::log(asteroid::LogLevel::warning, "supervisor", "service did not stop gracefully; sending SIGTERM");
    if (kill(child, SIGTERM) == -1 && errno != ESRCH) return false;
    if (wait_for_exit(child, status, kForcedShutdownTimeout)) return true;
    asteroid::log(asteroid::LogLevel::error, "supervisor", "service ignored SIGTERM; sending SIGKILL");
    if (kill(child, SIGKILL) == -1 && errno != ESRCH) return false;
    while (waitpid(child, &status, 0) == -1) {
        if (errno != EINTR) return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        asteroid::log(asteroid::LogLevel::error, "supervisor",
                      "usage: asteroid_supervisor <service-name> <service-executable-path> [service-args...]");
        return EXIT_FAILURE;
    }

    asteroid::security::IdentityPolicy policy{};
    posix_spawnattr_t spawn_attributes{};
    const posix_spawnattr_t* attributes = nullptr;
    const char* service_name = nullptr;
    const char* service_path = nullptr;
    char** child_argv = nullptr;
    bool attributes_initialized = false;
    if (std::strcmp(argv[1], "--identity-policy") == 0) {
        if (argc < 6) {
            asteroid::log(asteroid::LogLevel::error, "supervisor",
                "usage: asteroid_supervisor --identity-policy <path> <principal> <service-name> <executable> [args...]");
            return EXIT_FAILURE;
        }
        std::string error;
        if (!policy.load(argv[2], error)) {
            asteroid::log(asteroid::LogLevel::error, "supervisor", error);
            return EXIT_FAILURE;
        }
        if (!policy.has_permission(geteuid(), "service.manage")) {
            asteroid::log(asteroid::LogLevel::error, "supervisor",
                          "supervisor UID lacks service.manage");
            return EXIT_FAILURE;
        }
        const auto* principal = policy.find_name(argv[3]);
        if (principal == nullptr) {
            asteroid::log(asteroid::LogLevel::error, "supervisor", "service principal is missing from identity policy");
            return EXIT_FAILURE;
        }
        if (posix_spawnattr_init(&spawn_attributes) != 0) {
            asteroid::log(asteroid::LogLevel::error, "supervisor", "could not initialize spawn attributes");
            return EXIT_FAILURE;
        }
        attributes_initialized = true;
        if (posix_spawnattr_setxflags(&spawn_attributes, POSIX_SPAWN_SETCRED) != 0 ||
            posix_spawnattr_setcred(&spawn_attributes, principal->uid, principal->gid) != 0) {
            posix_spawnattr_destroy(&spawn_attributes);
            asteroid::log(asteroid::LogLevel::error, "supervisor", "could not configure service credentials");
            return EXIT_FAILURE;
        }
        attributes = &spawn_attributes;
        service_name = argv[4];
        service_path = argv[5];
        child_argv = &argv[5];
    } else {
        service_name = argv[1];
        service_path = argv[2];
        child_argv = &argv[2];
    }
    if (asteroid::ipc::service_available(service_name)) {
        asteroid::log(asteroid::LogLevel::error, "supervisor",
                      "service name is already registered; refusing duplicate startup");
        return EXIT_FAILURE;
    }

    pid_t service_pid = -1;
    const int spawn_result = posix_spawn(&service_pid, service_path, nullptr, attributes,
                                         child_argv, environ);
    if (attributes_initialized) posix_spawnattr_destroy(&spawn_attributes);
    if (spawn_result != 0) {
        asteroid::log(asteroid::LogLevel::error, "supervisor", "posix_spawn failed");
        return EXIT_FAILURE;
    }

    asteroid::log(asteroid::LogLevel::info, "supervisor", "service process started");
    int child_status = 0;
    if (!wait_for_service(service_pid, child_status, service_name)) {
        stop_child_after_start_failure(service_pid);
        return EXIT_FAILURE;
    }

    asteroid::log(asteroid::LogLevel::info, "supervisor", "service registered and responding to health checks");
    std::cout << "Commands: status, stop" << std::endl;

    struct sigaction action{};
    action.sa_handler = request_stop;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, nullptr) == -1 || sigaction(SIGTERM, &action, nullptr) == -1) {
        asteroid::log(asteroid::LogLevel::error, "supervisor", "could not install shutdown signal handlers");
        stop_child(service_pid, service_name, child_status);
        return EXIT_FAILURE;
    }

    struct pollfd input{STDIN_FILENO, POLLIN, 0};
    char command_buffer[128]{};
    bool input_closed = false;
    auto next_health_check = std::chrono::steady_clock::now() + kHealthCheckInterval;
    while (!input_closed && !stop_requested) {
        if (child_exited(service_pid, child_status)) {
            asteroid::log(asteroid::LogLevel::error, "supervisor", "service process exited unexpectedly");
            return EXIT_FAILURE;
        }
        if (std::chrono::steady_clock::now() >= next_health_check) {
            asteroid::ipc::Response response{};
            if (!asteroid::ipc::send_request(asteroid::ipc::Operation::health, "", response,
                                             service_name) ||
                response.service_pid != static_cast<std::uint32_t>(service_pid)) {
                asteroid::log(asteroid::LogLevel::error, "supervisor",
                              "service failed its periodic health check");
                stop_child(service_pid, service_name, child_status);
                return EXIT_FAILURE;
            }
            next_health_check = std::chrono::steady_clock::now() + kHealthCheckInterval;
        }

        input.revents = 0;
        const int poll_result = poll(&input, 1, 250);
        if (poll_result == -1) {
            if (errno == EINTR) {
                continue;
            }
            asteroid::log(asteroid::LogLevel::error, "supervisor", "poll on command input failed");
            stop_child(service_pid, service_name, child_status);
            return EXIT_FAILURE;
        }
        if (poll_result == 0) {
            continue;
        }
        if ((input.revents & (POLLIN | POLLHUP)) == 0) {
            asteroid::log(asteroid::LogLevel::error, "supervisor", "command input reported an error");
            stop_child(service_pid, service_name, child_status);
            return EXIT_FAILURE;
        }
        if (std::fgets(command_buffer, sizeof(command_buffer), stdin) == nullptr) {
            input_closed = true;
            break;
        }
        std::string command(command_buffer);
        while (!command.empty() && (command.back() == '\n' || command.back() == '\r')) {
            command.pop_back();
        }

        if (command == "status") {
            asteroid::ipc::Response response{};
            if (!asteroid::ipc::send_request(asteroid::ipc::Operation::health, "", response,
                                             service_name)) {
                asteroid::log(asteroid::LogLevel::error, "supervisor", "health request failed");
                stop_child(service_pid, service_name, child_status);
                return EXIT_FAILURE;
            }
            asteroid::log(asteroid::LogLevel::info, "supervisor",
                          std::string_view(response.payload, response.payload_size));
            next_health_check = std::chrono::steady_clock::now() + kHealthCheckInterval;
            continue;
        }

        if (command == "stop" || command.empty()) {
            if (!stop_child(service_pid, service_name, child_status)) {
                asteroid::log(asteroid::LogLevel::error, "supervisor", "failed to stop service process");
                return EXIT_FAILURE;
            }
            asteroid::log(asteroid::LogLevel::info, "supervisor", "service process stopped");
            return EXIT_SUCCESS;
        }

        asteroid::log(asteroid::LogLevel::warning, "supervisor", "unknown command; use status or stop");
    }

    // End-of-input and termination signals both request a controlled stop.
    if (!stop_child(service_pid, service_name, child_status)) {
        asteroid::log(asteroid::LogLevel::error, "supervisor", "failed to stop service process");
        return EXIT_FAILURE;
    }
    asteroid::log(asteroid::LogLevel::info, "supervisor", "service process stopped");
    return EXIT_SUCCESS;
}
