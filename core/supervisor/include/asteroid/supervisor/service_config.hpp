#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace asteroid::supervisor {

struct ManagedService {
    std::string id;
    std::string principal;
    std::string service_name;
    std::string executable;
    std::vector<std::string> dependencies;
    std::vector<std::string> arguments;
};

bool parse_service_config(std::string_view input,
                          std::vector<ManagedService>& services,
                          std::string& error);

}  // namespace asteroid::supervisor
