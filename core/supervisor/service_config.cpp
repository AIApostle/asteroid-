#include "asteroid/supervisor/service_config.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <sstream>

namespace asteroid::supervisor {
namespace {

constexpr std::size_t kMaxConfigBytes = 16 * 1024;
constexpr std::size_t kMaxLineBytes = 1024;
constexpr std::size_t kMaxServices = 16;
constexpr std::size_t kMaxArguments = 32;
constexpr std::size_t kMaxTokenBytes = 255;

bool valid_identifier(const std::string& value, bool allow_dots) {
    if (value.empty() || value.size() > kMaxTokenBytes ||
        !std::isalnum(static_cast<unsigned char>(value.front()))) {
        return false;
    }
    return std::all_of(value.begin(), value.end(), [allow_dots](unsigned char ch) {
        return std::isalnum(ch) || ch == '-' || ch == '_' || (allow_dots && ch == '.');
    });
}

bool parse_dependencies(const std::string& value,
                        std::vector<std::string>& dependencies) {
    if (value == "-") return true;
    std::set<std::string> unique;
    std::size_t start = 0;
    while (start < value.size()) {
        const auto end = value.find(',', start);
        const auto count = (end == std::string::npos ? value.size() : end) - start;
        const std::string dependency = value.substr(start, count);
        if (!valid_identifier(dependency, false) ||
            !unique.insert(dependency).second) {
            return false;
        }
        dependencies.push_back(dependency);
        if (end == std::string::npos) return true;
        start = end + 1;
    }
    return false;
}

}  // namespace

bool parse_service_config(std::string_view input,
                          std::vector<ManagedService>& services,
                          std::string& error) {
    services.clear();
    error.clear();
    if (input.empty() || input.size() > kMaxConfigBytes) {
        error = "service config must be between 1 byte and 16 KiB";
        return false;
    }

    std::istringstream stream{std::string(input)};
    std::string line;
    bool found_version = false;
    std::set<std::string> service_ids;
    std::set<std::string> service_names;
    std::size_t line_number = 0;
    while (std::getline(stream, line)) {
        ++line_number;
        if (line.size() > kMaxLineBytes) {
            error = "service config line exceeds 1024 bytes";
            return false;
        }
        const auto first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos || line[first] == '#') continue;

        std::istringstream tokens(line);
        std::vector<std::string> fields;
        std::string field;
        while (tokens >> field) {
            if (field.size() > kMaxTokenBytes) {
                error = "service config token exceeds 255 bytes";
                return false;
            }
            fields.push_back(field);
        }

        if (fields[0] == "schema_version") {
            if (found_version || fields.size() != 2 || fields[1] != "1") {
                error = "service config must declare schema_version 1 exactly once";
                return false;
            }
            found_version = true;
            continue;
        }
        if (!found_version) {
            error = "schema_version 1 must precede service entries";
            return false;
        }
        if (fields.size() < 7 || fields[0] != "service") {
            error = "line " + std::to_string(line_number) +
                    " must be a complete service entry";
            return false;
        }
        if (services.size() >= kMaxServices) {
            error = "service config exceeds the 16-service limit";
            return false;
        }
        if (!valid_identifier(fields[1], false) ||
            !valid_identifier(fields[2], true) ||
            !valid_identifier(fields[3], false) ||
            fields[4].empty() || fields[4][0] != '/' ||
            fields[6] != "never" || fields.size() - 7 > kMaxArguments) {
            error = "line " + std::to_string(line_number) +
                    " has an invalid service id, principal, name, executable, restart policy, or argument count";
            return false;
        }

        ManagedService service{};
        service.id = fields[1];
        service.principal = fields[2];
        service.service_name = fields[3];
        service.executable = fields[4];
        if (!parse_dependencies(fields[5], service.dependencies)) {
            error = "line " + std::to_string(line_number) +
                    " has an invalid dependency list";
            return false;
        }
        if (!service_ids.insert(service.id).second ||
            !service_names.insert(service.service_name).second) {
            error = "service config repeats a service id or IPC service name";
            return false;
        }
        service.arguments.assign(fields.begin() + 7, fields.end());
        services.push_back(std::move(service));
    }

    if (!found_version || services.empty()) {
        error = "service config needs schema_version 1 and at least one service";
        return false;
    }

    for (const auto& service : services) {
        for (const auto& dependency : service.dependencies) {
            if (service_ids.count(dependency) == 0 || dependency == service.id) {
                error = "service config has an unknown or self dependency";
                return false;
            }
        }
    }

    std::vector<ManagedService> ordered;
    std::set<std::string> started;
    while (ordered.size() < services.size()) {
        bool made_progress = false;
        for (const auto& service : services) {
            if (started.count(service.id) != 0) continue;
            const bool ready = std::all_of(
                service.dependencies.begin(), service.dependencies.end(),
                [&started](const std::string& dependency) {
                    return started.count(dependency) != 0;
                });
            if (ready) {
                started.insert(service.id);
                ordered.push_back(service);
                made_progress = true;
            }
        }
        if (!made_progress) {
            error = "service config dependencies contain a cycle";
            return false;
        }
    }
    services = std::move(ordered);
    return true;
}

}  // namespace asteroid::supervisor
