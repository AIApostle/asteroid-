#pragma once

#include <string_view>

namespace asteroid {

enum class LogLevel {
    info,
    warning,
    error,
};

void log(LogLevel level, std::string_view service, std::string_view message);

}  // namespace asteroid
