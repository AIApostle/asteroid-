#include "asteroid/security/identity_policy.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstdint>
#include <fstream>
#include <limits>
#include <sys/stat.h>

namespace asteroid::security {
namespace {

std::string trim(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
}

bool valid_name(const std::string& value) {
    if (value.empty() || value.size() > 64 || value.front() < 'a' || value.front() > 'z') return false;
    return std::all_of(value.begin(), value.end(), [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
               ch == '.' || ch == '_' || ch == '-';
    });
}

bool parse_id(const std::string& value, std::uint64_t& result) {
    if (value.empty() || value.front() == '-') return false;
    char* end = nullptr;
    errno = 0;
    const unsigned long long parsed = std::strtoull(value.c_str(), &end, 10);
    if (errno != 0 || end == value.c_str() || *end != '\0') return false;
    result = static_cast<std::uint64_t>(parsed);
    return true;
}

}  // namespace

bool IdentityPolicy::load(const std::string& path, std::string& error) {
    struct stat metadata{};
    if (stat(path.c_str(), &metadata) != 0 || !S_ISREG(metadata.st_mode) ||
        metadata.st_uid != 0 || (metadata.st_mode & (S_IWGRP | S_IWOTH)) != 0) {
        error = "identity policy must be a root-owned regular file not writable by group or others";
        return false;
    }
    std::ifstream input(path);
    if (!input) { error = "identity policy is missing or unreadable"; return false; }
    std::vector<Principal> principals;
    std::vector<std::pair<std::string, std::string>> grants;
    bool schema_seen = false;
    std::string line;
    std::size_t line_number = 0;
    while (std::getline(input, line)) {
        ++line_number;
        if (line.size() > 512 || line_number > 2048) {
            error = "identity policy exceeds size limits";
            return false;
        }
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const auto equal = line.find('=');
        if (equal == std::string::npos) {
            error = "identity policy line " + std::to_string(line_number) + " has no '='";
            return false;
        }
        const std::string key = trim(line.substr(0, equal));
        const std::string value = trim(line.substr(equal + 1));
        if (key == "schema_version") {
            if (schema_seen || value != "1") { error = "identity policy schema_version must be exactly 1"; return false; }
            schema_seen = true;
        } else if (key == "principal") {
            const auto first = value.find(',');
            const auto second = first == std::string::npos ? first : value.find(',', first + 1);
            if (first == std::string::npos || second == std::string::npos ||
                value.find(',', second + 1) != std::string::npos) {
                error = "principal must be name,uid,gid";
                return false;
            }
            Principal principal{};
            principal.name = trim(value.substr(0, first));
            std::uint64_t uid = 0, gid = 0;
            if (!valid_name(principal.name) ||
                !parse_id(trim(value.substr(first + 1, second - first - 1)), uid) ||
                !parse_id(trim(value.substr(second + 1)), gid) ||
                uid > std::numeric_limits<uid_t>::max() || gid > std::numeric_limits<gid_t>::max()) {
                error = "principal name or numeric ID is invalid";
                return false;
            }
            principal.uid = static_cast<uid_t>(uid);
            principal.gid = static_cast<gid_t>(gid);
            if (std::any_of(principals.begin(), principals.end(), [&](const Principal& existing) {
                    return existing.name == principal.name || existing.uid == principal.uid;
                })) {
                error = "principal names and UIDs must be unique";
                return false;
            }
            principals.push_back(std::move(principal));
        } else if (key == "grant") {
            const auto comma = value.find(',');
            if (comma == std::string::npos || value.find(',', comma + 1) != std::string::npos) {
                error = "grant must be principal,permission";
                return false;
            }
            const std::string principal = trim(value.substr(0, comma));
            const std::string permission = trim(value.substr(comma + 1));
            if (!valid_name(principal) || !valid_name(permission)) {
                error = "grant principal or permission is invalid";
                return false;
            }
            grants.emplace_back(principal, permission);
        } else {
            error = "unknown identity policy key: " + key;
            return false;
        }
    }
    if (!input.eof() || !schema_seen || principals.empty()) {
        error = "identity policy is incomplete or could not be read";
        return false;
    }
    for (const auto& grant : grants) {
        const auto principal = std::find_if(principals.begin(), principals.end(),
            [&](const Principal& item) { return item.name == grant.first; });
        if (principal == principals.end() || !principal->permissions.insert(grant.second).second) {
            error = "grant references an unknown principal or duplicates a permission";
            return false;
        }
    }
    principals_ = std::move(principals);
    return true;
}

const Principal* IdentityPolicy::find_name(const std::string& name) const {
    const auto found = std::find_if(principals_.begin(), principals_.end(),
        [&](const Principal& principal) { return principal.name == name; });
    return found == principals_.end() ? nullptr : &*found;
}

const Principal* IdentityPolicy::find_uid(uid_t uid) const {
    const auto found = std::find_if(principals_.begin(), principals_.end(),
        [&](const Principal& principal) { return principal.uid == uid; });
    return found == principals_.end() ? nullptr : &*found;
}

bool IdentityPolicy::has_permission(uid_t uid, const std::string& permission) const {
    const Principal* principal = find_uid(uid);
    return principal != nullptr && principal->permissions.count(permission) != 0;
}

bool IdentityPolicy::grants_exactly(uid_t uid, const std::vector<std::string>& permissions) const {
    const Principal* principal = find_uid(uid);
    if (principal == nullptr || principal->permissions.size() != permissions.size()) return false;
    for (const std::string& permission : permissions) {
        if (principal->permissions.count(permission) == 0) return false;
    }
    return true;
}

}  // namespace asteroid::security
