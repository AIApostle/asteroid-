#pragma once

#include <set>
#include <string>
#include <vector>
#include <sys/types.h>

namespace asteroid::security {

struct Principal {
    std::string name;
    uid_t uid{0};
    gid_t gid{0};
    std::set<std::string> permissions;
};

class IdentityPolicy {
public:
    bool load(const std::string& path, std::string& error);
    const Principal* find_name(const std::string& name) const;
    const Principal* find_uid(uid_t uid) const;
    bool has_permission(uid_t uid, const std::string& permission) const;
    bool grants_exactly(uid_t uid, const std::vector<std::string>& permissions) const;

private:
    std::vector<Principal> principals_;
};

}  // namespace asteroid::security
