#include "asteroid/log.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <poll.h>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace {

constexpr auto kPollInterval = std::chrono::milliseconds(100);
constexpr auto kGracefulShutdownTimeout = std::chrono::seconds(5);
constexpr auto kForcedShutdownTimeout = std::chrono::seconds(2);
constexpr auto kHeartbeatTimeout = std::chrono::seconds(3);
constexpr const char* kHeartbeatEnvironmentPrefix =
    "ASTEROID_GUARDIAN_HEARTBEAT_FD=";
volatile std::sig_atomic_t stop_requested = 0;

void request_stop(int) {
    stop_requested = 1;
}

void pause_for_poll() {
    const timespec delay{0, 100'000'000};
    nanosleep(&delay, nullptr);
}

bool wait_for_child(pid_t child, int& status, std::chrono::seconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    do {
        const pid_t result = waitpid(child, &status, WNOHANG);
        if (result == child) return true;
        if (result == -1 && errno != EINTR) return false;
        pause_for_poll();
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
}

bool process_group_exists(pid_t process_group) {
    if (kill(-process_group, 0) == 0 || errno == EPERM) return true;
    if (errno == ESRCH) return false;
    asteroid::log(asteroid::LogLevel::error, "guardian",
                  std::string("could not inspect managed process group: ") +
                      std::strerror(errno));
    return true;
}

bool wait_for_group_exit(pid_t process_group, std::chrono::seconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (!process_group_exists(process_group)) return true;
        pause_for_poll();
    }
    return !process_group_exists(process_group);
}

bool terminate_group(pid_t process_group) {
    if (!process_group_exists(process_group)) return true;
    if (kill(-process_group, SIGTERM) == -1 && errno != ESRCH) {
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      std::string("could not send SIGTERM to managed process group: ") +
                          std::strerror(errno));
        return false;
    }
    if (wait_for_group_exit(process_group, kGracefulShutdownTimeout)) return true;

    asteroid::log(asteroid::LogLevel::warning, "guardian",
                  "managed process group did not exit after SIGTERM; sending SIGKILL");
    if (kill(-process_group, SIGKILL) == -1 && errno != ESRCH) {
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      std::string("could not send SIGKILL to managed process group: ") +
                          std::strerror(errno));
        return false;
    }
    if (!wait_for_group_exit(process_group, kForcedShutdownTimeout)) {
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      "managed process group remains after SIGKILL");
        return false;
    }
    return true;
}

int child_exit_code(int status) {
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return EXIT_FAILURE;
    return EXIT_FAILURE;
}

void close_fd(int& fd) {
    if (fd >= 0) {
        close(fd);
        fd = -1;
    }
}

void forward_supervisor_input(int& supervisor_input, bool& input_closed) {
    char buffer[128];
    const ssize_t count = read(STDIN_FILENO, buffer, sizeof(buffer));
    if (count == 0) {
        close_fd(supervisor_input);
        input_closed = true;
        return;
    }
    if (count < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) return;
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      std::string("could not read Supervisor command input: ") +
                          std::strerror(errno));
        close_fd(supervisor_input);
        input_closed = true;
        return;
    }

    ssize_t forwarded = 0;
    while (forwarded < count) {
        const ssize_t written =
            write(supervisor_input, buffer + forwarded,
                  static_cast<std::size_t>(count - forwarded));
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            asteroid::log(asteroid::LogLevel::error, "guardian",
                          std::string("could not forward Supervisor command input: ") +
                              (written == 0 ? "write returned zero" : std::strerror(errno)));
            close_fd(supervisor_input);
            input_closed = true;
            return;
        }
        forwarded += written;
    }
}

bool move_above_standard_streams(int& fd) {
    if (fd > STDERR_FILENO) return true;
    const int replacement = fcntl(fd, F_DUPFD, STDERR_FILENO + 1);
    if (replacement == -1) return false;
    close_fd(fd);
    fd = replacement;
    return true;
}

bool set_nonblocking(int fd) {
    const int flags = fcntl(fd, F_GETFL);
    return flags != -1 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) != -1;
}

bool read_heartbeats(int fd, bool& writer_closed) {
    char buffer[128];
    bool received = false;
    while (true) {
        const ssize_t count = read(fd, buffer, sizeof(buffer));
        if (count > 0) {
            received = true;
            continue;
        }
        if (count == 0) {
            writer_closed = true;
            return received;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return received;
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      std::string("could not read Supervisor heartbeat: ") +
                          std::strerror(errno));
        writer_closed = true;
        return received;
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2 || argv[1][0] != '/') {
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      "usage: asteroid_guardian <absolute-supervisor-path> [supervisor-args...]");
        return EXIT_FAILURE;
    }
    if (geteuid() != 0) {
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      "guardian must run as root to contain configured service processes");
        return EXIT_FAILURE;
    }

    struct sigaction action{};
    action.sa_handler = request_stop;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, nullptr) == -1 ||
        sigaction(SIGTERM, &action, nullptr) == -1) {
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      "could not install shutdown signal handlers");
        return EXIT_FAILURE;
    }
    posix_spawnattr_t attributes{};
    if (posix_spawnattr_init(&attributes) != 0) {
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      "could not initialize supervisor spawn attributes");
        return EXIT_FAILURE;
    }
    const bool configured =
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP) == 0 &&
        posix_spawnattr_setpgroup(&attributes, 0) == 0;
    if (!configured) {
        posix_spawnattr_destroy(&attributes);
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      "could not isolate supervisor process group");
        return EXIT_FAILURE;
    }

    int input_pipe[2]{-1, -1};
    if (pipe(input_pipe) == -1 ||
        !move_above_standard_streams(input_pipe[0]) ||
        !move_above_standard_streams(input_pipe[1])) {
        close_fd(input_pipe[0]);
        close_fd(input_pipe[1]);
        posix_spawnattr_destroy(&attributes);
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      "could not create Supervisor command pipe");
        return EXIT_FAILURE;
    }

    int heartbeat_pipe[2]{-1, -1};
    if (pipe(heartbeat_pipe) == -1 ||
        !move_above_standard_streams(heartbeat_pipe[0]) ||
        !move_above_standard_streams(heartbeat_pipe[1]) ||
        !set_nonblocking(heartbeat_pipe[0])) {
        close_fd(input_pipe[0]);
        close_fd(input_pipe[1]);
        close_fd(heartbeat_pipe[0]);
        close_fd(heartbeat_pipe[1]);
        posix_spawnattr_destroy(&attributes);
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      "could not create Supervisor heartbeat pipe");
        return EXIT_FAILURE;
    }

    posix_spawn_file_actions_t file_actions{};
    const int file_actions_result = posix_spawn_file_actions_init(&file_actions);
    const bool file_actions_configured =
        file_actions_result == 0 &&
        posix_spawn_file_actions_adddup2(&file_actions, input_pipe[0],
                                         STDIN_FILENO) == 0 &&
        posix_spawn_file_actions_addclose(&file_actions, input_pipe[0]) == 0 &&
        posix_spawn_file_actions_addclose(&file_actions, input_pipe[1]) == 0 &&
        posix_spawn_file_actions_addclose(&file_actions, heartbeat_pipe[0]) == 0;
    if (!file_actions_configured) {
        if (file_actions_result == 0) posix_spawn_file_actions_destroy(&file_actions);
        close_fd(input_pipe[0]);
        close_fd(input_pipe[1]);
        close_fd(heartbeat_pipe[0]);
        close_fd(heartbeat_pipe[1]);
        posix_spawnattr_destroy(&attributes);
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      "could not configure Supervisor command and heartbeat pipes");
        return EXIT_FAILURE;
    }

    std::vector<char*> supervisor_argv;
    supervisor_argv.reserve(static_cast<std::size_t>(argc));
    for (int index = 1; index < argc; ++index) supervisor_argv.push_back(argv[index]);
    supervisor_argv.push_back(nullptr);

    std::vector<char*> supervisor_environment;
    for (char** item = environ; item != nullptr && *item != nullptr; ++item) {
        if (std::strncmp(*item, kHeartbeatEnvironmentPrefix,
                         std::strlen(kHeartbeatEnvironmentPrefix)) != 0) {
            supervisor_environment.push_back(*item);
        }
    }
    std::string heartbeat_environment =
        std::string(kHeartbeatEnvironmentPrefix) +
        std::to_string(heartbeat_pipe[1]);
    supervisor_environment.push_back(heartbeat_environment.data());
    supervisor_environment.push_back(nullptr);

    pid_t supervisor_pid = -1;
    const int spawn_result =
        posix_spawn(&supervisor_pid, argv[1], &file_actions, &attributes,
                    supervisor_argv.data(), supervisor_environment.data());
    posix_spawn_file_actions_destroy(&file_actions);
    posix_spawnattr_destroy(&attributes);
    close_fd(input_pipe[0]);
    close_fd(heartbeat_pipe[1]);
    if (spawn_result != 0) {
        close_fd(input_pipe[1]);
        close_fd(heartbeat_pipe[0]);
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      std::string("could not start Supervisor: ") +
                          std::strerror(spawn_result));
        return EXIT_FAILURE;
    }
    int supervisor_input = input_pipe[1];
    int status = 0;
    struct sigaction ignore_pipe{};
    ignore_pipe.sa_handler = SIG_IGN;
    sigemptyset(&ignore_pipe.sa_mask);
    if (sigaction(SIGPIPE, &ignore_pipe, nullptr) == -1) {
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      "could not ignore closed Supervisor command pipe");
        close_fd(supervisor_input);
        terminate_group(supervisor_pid);
        wait_for_child(supervisor_pid, status, kForcedShutdownTimeout);
        close_fd(heartbeat_pipe[0]);
        return EXIT_FAILURE;
    }

    const pid_t managed_process_group = supervisor_pid;
    std::cout << "Guardian watching supervisor pid=" << supervisor_pid
              << " process_group=" << managed_process_group
              << " heartbeat_timeout_seconds=" << kHeartbeatTimeout.count()
              << std::endl;

    bool child_reaped = false;
    bool input_closed = false;
    bool heartbeat_writer_closed = false;
    auto last_heartbeat = std::chrono::steady_clock::now();
    if (stop_requested) {
        if (kill(supervisor_pid, SIGTERM) == -1 && errno != ESRCH) {
            asteroid::log(asteroid::LogLevel::error, "guardian",
                          "could not request Supervisor shutdown");
        }
    }

    while (!child_reaped) {
        const pid_t result = waitpid(supervisor_pid, &status, WNOHANG);
        if (result == supervisor_pid) {
            child_reaped = true;
            break;
        }
        if (result == -1 && errno != EINTR) {
            asteroid::log(asteroid::LogLevel::error, "guardian",
                          std::string("could not wait for Supervisor: ") +
                              std::strerror(errno));
            close_fd(supervisor_input);
            close_fd(heartbeat_pipe[0]);
            terminate_group(managed_process_group);
            return EXIT_FAILURE;
        }
        if (stop_requested) {
            if (kill(supervisor_pid, SIGTERM) == -1 && errno != ESRCH) {
                asteroid::log(asteroid::LogLevel::error, "guardian",
                              "could not request Supervisor shutdown");
            }
            if (wait_for_child(supervisor_pid, status, kGracefulShutdownTimeout)) {
                child_reaped = true;
                break;
            }
            asteroid::log(asteroid::LogLevel::warning, "guardian",
                          "Supervisor did not stop gracefully; containing process group");
            if (!terminate_group(managed_process_group)) {
                asteroid::log(asteroid::LogLevel::error, "guardian",
                              "could not confirm managed process cleanup");
            }
            close_fd(supervisor_input);
            if (!wait_for_child(supervisor_pid, status, kForcedShutdownTimeout)) {
                asteroid::log(asteroid::LogLevel::error, "guardian",
                              "could not reap Supervisor after process-group cleanup");
            }
            close_fd(heartbeat_pipe[0]);
            return EXIT_FAILURE;
        }

        struct pollfd events[2]{
            {heartbeat_pipe[0], POLLIN, 0},
            {input_closed ? -1 : STDIN_FILENO, POLLIN, 0},
        };
        const int poll_result = poll(events, 2, static_cast<int>(kPollInterval.count()));
        if (poll_result == -1) {
            if (errno == EINTR) continue;
            asteroid::log(asteroid::LogLevel::error, "guardian",
                          std::string("could not wait for Supervisor heartbeat: ") +
                              std::strerror(errno));
            terminate_group(managed_process_group);
            close_fd(supervisor_input);
            close_fd(heartbeat_pipe[0]);
            if (!wait_for_child(supervisor_pid, status,
                                kForcedShutdownTimeout)) {
                asteroid::log(asteroid::LogLevel::error, "guardian",
                              "could not reap Supervisor after watchdog cleanup");
            }
            return EXIT_FAILURE;
        }
        if (poll_result > 0) {
            if ((events[0].revents & POLLIN) != 0 &&
                read_heartbeats(heartbeat_pipe[0], heartbeat_writer_closed)) {
                last_heartbeat = std::chrono::steady_clock::now();
            }
            if ((events[0].revents & (POLLERR | POLLNVAL | POLLHUP)) != 0) {
                heartbeat_writer_closed = true;
            }
            if (!input_closed &&
                (events[1].revents & (POLLIN | POLLERR | POLLNVAL | POLLHUP)) != 0) {
                forward_supervisor_input(supervisor_input, input_closed);
            }
        }
        if (heartbeat_writer_closed ||
            std::chrono::steady_clock::now() - last_heartbeat >=
                kHeartbeatTimeout) {
            if (heartbeat_writer_closed &&
                wait_for_child(supervisor_pid, status, std::chrono::seconds(1))) {
                child_reaped = true;
                break;
            }
            asteroid::log(asteroid::LogLevel::error, "guardian",
                          heartbeat_writer_closed
                              ? "Supervisor heartbeat channel closed; containing process group"
                              : "Supervisor heartbeat timed out; containing process group");
            terminate_group(managed_process_group);
            close_fd(supervisor_input);
            close_fd(heartbeat_pipe[0]);
            if (!wait_for_child(supervisor_pid, status,
                                kForcedShutdownTimeout)) {
                asteroid::log(asteroid::LogLevel::error, "guardian",
                              "could not reap Supervisor after watchdog cleanup");
            }
            return EXIT_FAILURE;
        }
    }

    close_fd(supervisor_input);
    close_fd(heartbeat_pipe[0]);
    const bool group_was_empty = !process_group_exists(managed_process_group);
    const bool contained = terminate_group(managed_process_group);
    if (!contained) return EXIT_FAILURE;
    if (!group_was_empty) {
        asteroid::log(asteroid::LogLevel::error, "guardian",
                      "Supervisor exited while managed descendants remained; descendants were terminated");
        return EXIT_FAILURE;
    }
    return child_exit_code(status);
}
