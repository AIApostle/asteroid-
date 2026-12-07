#include "asteroid/log.hpp"

#include <chrono>
#include <ctime>
#include <iostream>
#include <unistd.h>

namespace asteroid {
namespace {

const char* label(LogLevel level) {
    switch (level) {
        case LogLevel::info:
            return "INFO";
        case LogLevel::warning:
            return "WARN";
        case LogLevel::error:
            return "ERROR";
    }
    return "UNKNOWN";
}

}  // namespace

void log(LogLevel level, std::string_view service, std::string_view message) {
    std::ostream& output = level == LogLevel::error ? std::cerr : std::cout;
    const auto now = std::chrono::system_clock::now();
    const std::time_t timestamp = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
    gmtime_r(&timestamp, &utc);
    char formatted_time[32]{};
    std::strftime(formatted_time, sizeof(formatted_time), "%Y-%m-%dT%H:%M:%SZ", &utc);

    output << "timestamp=" << formatted_time
           << " service=" << service
           << " pid=" << getpid()
           << " severity=" << label(level)
           << " event=" << message << std::endl;
}

}  // namespace asteroid
