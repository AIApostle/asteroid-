#include "asteroid/supervisor/service_config.hpp"
#include "asteroid/ipc/qnx_client.hpp"
#include "asteroid/log.hpp"
#include "asteroid/security/identity_policy.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <fcntl.h>
#include <iostream>
#include <limits>
#include <poll.h>
#include <spawn.h>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace {

constexpr auto kStartupTimeout = std::chrono::seconds(5);
constexpr auto kHealthCheckInterval = std::chrono::seconds(5);
constexpr auto kGracefulShutdownTimeout = std::chrono::seconds(3);
constexpr auto kForcedShutdownTimeout = std::chrono::seconds(1);
constexpr const char* kGuardianHeartbeatEnvironment =
    "ASTEROID_GUARDIAN_HEARTBEAT_FD";
volatile std::sig_atomic_t stop_requested = 0;
int guardian_heartbeat_fd = -1;

void request_stop(int) {
    stop_requested = 1;
}

bool initialize_guardian_heartbeat() {
    const char* value = std::getenv(kGuardianHeartbeatEnvironment);
    if (value == nullptr) return true;

    char* end = nullptr;
    errno = 0;
    const long parsed_fd = std::strtol(value, &end, 10);
    if (errno != 0 || end == value || *end != '\0' || parsed_fd < 3 ||
        parsed_fd > std::numeric_limits<int>::max()) {
        asteroid::log(asteroid::LogLevel::error, "supervisor",
                      "guardian heartbeat descriptor is invalid");
        return false;
    }

    guardian_heartbeat_fd = static_cast<int>(parsed_fd);
    const int descriptor_flags = fcntl(guardian_heartbeat_fd, F_GETFD);
    const int status_flags = fcntl(guardian_heartbeat_fd, F_GETFL);
    struct stat descriptor_metadata{};
    if (descriptor_flags == -1 || status_flags == -1 ||
        fstat(guardian_heartbeat_fd, &descriptor_metadata) == -1 ||
        !S_ISFIFO(descriptor_metadata.st_mode) ||
        (status_flags & O_ACCMODE) != O_WRONLY ||
        fcntl(guardian_heartbeat_fd, F_SETFD, descriptor_flags | FD_CLOEXEC) == -1 ||
        fcntl(guardian_heartbeat_fd, F_SETFL, status_flags | O_NONBLOCK) == -1 ||
        unsetenv(kGuardianHeartbeatEnvironment) == -1) {
        asteroid::log(asteroid::LogLevel::error, "supervisor",
                      "could not initialize guardian heartbeat descriptor");
        return false;
    }

    struct sigaction action{};
    action.sa_handler = SIG_IGN;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGPIPE, &action, nullptr) == -1) {
        asteroid::log(asteroid::LogLevel::error, "supervisor",
                      "could not configure guardian heartbeat pipe handling");
        return false;
    }
    return true;
}

void publish_guardian_heartbeat() {
    if (guardian_heartbeat_fd < 0) return;

    const char heartbeat = 'H';
    ssize_t result = -1;
    do {
        result = write(guardian_heartbeat_fd, &heartbeat, sizeof(heartbeat));
    } while (result == -1 && errno == EINTR);
    if (result == static_cast<ssize_t>(sizeof(heartbeat))) return;

    const std::string detail =
        result == -1 ? std::strerror(errno) : "write returned an unexpected length";
    asteroid::log(asteroid::LogLevel::error, "supervisor",
                  std::string("guardian heartbeat failed: ") + detail);
    close(guardian_heartbeat_fd);
    guardian_heartbeat_fd = -1;
    stop_requested = 1;
}

void pause_for_poll() {
    publish_guardian_heartbeat();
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

struct RunningService {
    const asteroid::supervisor::ManagedService* config;
    pid_t pid;
};

bool load_platform_config(const char* path,
                          std::vector<asteroid::supervisor::ManagedService>& services,
                          std::string& error) {
    const int fd = open(path, O_RDONLY);
    if (fd == -1) {
        error = "could not open platform service config";
        return false;
    }

    struct stat metadata{};
    if (fstat(fd, &metadata) == -1 || !S_ISREG(metadata.st_mode) ||
        metadata.st_uid != 0 || (metadata.st_mode & (S_IWGRP | S_IWOTH)) != 0 ||
        metadata.st_size < 1 || metadata.st_size > 16 * 1024) {
        close(fd);
        error = "platform service config must be a root-owned regular file, not group/world writable, and at most 16 KiB";
        return false;
    }

    std::string contents(static_cast<std::size_t>(metadata.st_size), '\0');
    std::size_t offset = 0;
    while (offset < contents.size()) {
        const ssize_t count = read(fd, &contents[offset], contents.size() - offset);
        if (count > 0) {
            offset += static_cast<std::size_t>(count);
            continue;
        }
        if (count == -1 && errno == EINTR) continue;
        close(fd);
        error = "could not read complete platform service config";
        return false;
    }
    if (close(fd) == -1) {
        error = "could not close platform service config";
        return false;
    }
    return asteroid::supervisor::parse_service_config(contents, services, error);
}

bool spawn_managed_service(const asteroid::supervisor::ManagedService& service,
                           const asteroid::security::IdentityPolicy& policy,
                           pid_t& pid) {
    const auto* principal = policy.find_name(service.principal);
    if (principal == nullptr) {
        asteroid::log(asteroid::LogLevel::error, "supervisor",
                      "configured service principal is missing from identity policy");
        return false;
    }
    posix_spawnattr_t attributes{};
    if (posix_spawnattr_init(&attributes) != 0) {
        asteroid::log(asteroid::LogLevel::error, "supervisor",
                      "could not initialize service spawn attributes");
        return false;
    }
    const bool configured =
        posix_spawnattr_setxflags(&attributes, POSIX_SPAWN_SETCRED) == 0 &&
        posix_spawnattr_setcred(&attributes, principal->uid, principal->gid) == 0;
    if (!configured) {
        posix_spawnattr_destroy(&attributes);
        asteroid::log(asteroid::LogLevel::error, "supervisor",
                      "could not configure service credentials");
        return false;
    }

    std::vector<char*> child_argv;
    child_argv.reserve(service.arguments.size() + 2);
    child_argv.push_back(const_cast<char*>(service.executable.c_str()));
    for (const auto& argument : service.arguments) {
        child_argv.push_back(const_cast<char*>(argument.c_str()));
    }
    child_argv.push_back(nullptr);
    const int result = posix_spawn(&pid, service.executable.c_str(), nullptr, &attributes,
                                   child_argv.data(), environ);
    posix_spawnattr_destroy(&attributes);
    if (result != 0) {
        asteroid::log(asteroid::LogLevel::error, "supervisor",
                      std::string("could not spawn configured service: ") +
                          std::strerror(result));
        return false;
    }
    return true;
}

bool service_is_healthy(const RunningService& service, std::string& detail) {
    asteroid::ipc::Response response{};
    if (!asteroid::ipc::send_request(asteroid::ipc::Operation::health, "",
                                     response, service.config->service_name.c_str()) ||
        response.service_pid != static_cast<std::uint32_t>(service.pid) ||
        response.payload_size > sizeof(response.payload)) {
        detail = "unavailable or reporting an unexpected process ID";
        return false;
    }
    detail.assign(response.payload, response.payload_size);
    return true;
}

bool stop_managed_services(std::vector<RunningService>& running) {
    bool stopped = true;
    for (auto service = running.rbegin(); service != running.rend(); ++service) {
        int status = 0;
        if (!stop_child(service->pid, service->config->service_name.c_str(), status)) {
            asteroid::log(asteroid::LogLevel::error, "supervisor",
                          "failed to stop a managed service");
            stopped = false;
        }
    }
    running.clear();
    return stopped;
}

int run_platform_services(const char* config_path, const char* identity_policy_path) {
    std::vector<asteroid::supervisor::ManagedService> configured_services;
    std::string error;
    if (!load_platform_config(config_path, configured_services, error)) {
        asteroid::log(asteroid::LogLevel::error, "supervisor", error);
        return EXIT_FAILURE;
    }

    asteroid::security::IdentityPolicy policy{};
    if (!policy.load(identity_policy_path, error)) {
        asteroid::log(asteroid::LogLevel::error, "supervisor", error);
        return EXIT_FAILURE;
    }
    if (!policy.has_permission(geteuid(), "service.manage")) {
        asteroid::log(asteroid::LogLevel::error, "supervisor",
                      "supervisor UID lacks service.manage");
        return EXIT_FAILURE;
    }

    struct sigaction action{};
    action.sa_handler = request_stop;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, nullptr) == -1 ||
        sigaction(SIGTERM, &action, nullptr) == -1) {
        asteroid::log(asteroid::LogLevel::error, "supervisor",
                      "could not install shutdown signal handlers");
        return EXIT_FAILURE;
    }

    std::vector<RunningService> running;
    running.reserve(configured_services.size());
    for (const auto& service : configured_services) {
        if (stop_requested) {
            return stop_managed_services(running) ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        if (asteroid::ipc::service_available(service.service_name.c_str())) {
            asteroid::log(asteroid::LogLevel::error, "supervisor",
                          "configured service name is already registered");
            stop_managed_services(running);
            return EXIT_FAILURE;
        }
        pid_t pid = -1;
        if (!spawn_managed_service(service, policy, pid)) {
            stop_managed_services(running);
            return EXIT_FAILURE;
        }
        running.push_back({&service, pid});
        asteroid::log(asteroid::LogLevel::info, "supervisor",
                      "configured service process started");
        int status = 0;
        if (!wait_for_service(pid, status, service.service_name.c_str())) {
            stop_child_after_start_failure(pid);
            running.pop_back();
            stop_managed_services(running);
            return EXIT_FAILURE;
        }
        if (stop_requested) {
            return stop_managed_services(running) ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        asteroid::log(asteroid::LogLevel::info, "supervisor",
                      "configured service registered and healthy");
    }

    std::cout << "Managed " << running.size()
              << " services. Commands: status, stop" << std::endl;
    struct pollfd input{STDIN_FILENO, POLLIN, 0};
    char command_buffer[128]{};
    bool input_closed = false;
    auto next_health_check = std::chrono::steady_clock::now() + kHealthCheckInterval;
    while (!input_closed && !stop_requested) {
        publish_guardian_heartbeat();
        for (std::size_t index = 0; index < running.size(); ++index) {
            int status = 0;
            if (child_exited(running[index].pid, status)) {
                asteroid::log(asteroid::LogLevel::error, "supervisor",
                              "managed service exited unexpectedly");
                running.erase(running.begin() + static_cast<std::ptrdiff_t>(index));
                stop_managed_services(running);
                return EXIT_FAILURE;
            }
        }
        if (std::chrono::steady_clock::now() >= next_health_check) {
            for (const auto& service : running) {
                std::string detail;
                if (!service_is_healthy(service, detail)) {
                    asteroid::log(asteroid::LogLevel::error, "supervisor",
                                  "managed service failed its periodic health check");
                    stop_managed_services(running);
                    return EXIT_FAILURE;
                }
            }
            next_health_check = std::chrono::steady_clock::now() + kHealthCheckInterval;
        }

        input.revents = 0;
        const int poll_result = poll(&input, 1, 250);
        if (poll_result == -1) {
            if (errno == EINTR) continue;
            asteroid::log(asteroid::LogLevel::error, "supervisor",
                          "poll on command input failed");
            stop_managed_services(running);
            return EXIT_FAILURE;
        }
        if (poll_result == 0) continue;
        if ((input.revents & (POLLIN | POLLHUP)) == 0) {
            asteroid::log(asteroid::LogLevel::error, "supervisor",
                          "command input reported an error");
            stop_managed_services(running);
            return EXIT_FAILURE;
        }
        if (std::fgets(command_buffer, sizeof(command_buffer), stdin) == nullptr) {
            input_closed = true;
            break;
        }
        std::string command(command_buffer);
        while (!command.empty() &&
               (command.back() == '\n' || command.back() == '\r')) {
            command.pop_back();
        }
        if (command == "status") {
            bool healthy = true;
            for (const auto& service : running) {
                std::string detail;
                const bool service_healthy = service_is_healthy(service, detail);
                std::cout << service.config->id << ": "
                          << (service_healthy ? "healthy" : "unhealthy")
                          << " (" << detail << ")\n";
                healthy = healthy && service_healthy;
            }
            std::cout << (healthy ? "Platform healthy" : "Platform degraded")
                      << std::endl;
            next_health_check = std::chrono::steady_clock::now() + kHealthCheckInterval;
            continue;
        }
        if (command == "stop" || command.empty()) break;
        asteroid::log(asteroid::LogLevel::warning, "supervisor",
                      "unknown command; use status or stop");
    }

    if (!stop_managed_services(running)) return EXIT_FAILURE;
    asteroid::log(asteroid::LogLevel::info, "supervisor",
                  "all managed services stopped");
    return EXIT_SUCCESS;
}

}  // namespace

int main(int argc, char** argv) {
    if (!initialize_guardian_heartbeat()) return EXIT_FAILURE;
    publish_guardian_heartbeat();

    if (argc == 5 && std::strcmp(argv[1], "--platform-config") == 0 &&
        std::strcmp(argv[3], "--identity-policy") == 0) {
        return run_platform_services(argv[2], argv[4]);
    }
    if (argc < 3) {
        asteroid::log(asteroid::LogLevel::error, "supervisor",
                      "usage: asteroid_supervisor <service-name> <service-executable-path> [service-args...] | --platform-config <path> --identity-policy <path>");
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
//terminal user interface we would implement that, and check if qnx actually work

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
