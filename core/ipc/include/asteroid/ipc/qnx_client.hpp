#pragma once

#include "asteroid/ipc/protocol.hpp"

#include <string_view>

namespace asteroid::ipc {

bool send_request(Operation operation, std::string_view payload, Response& response,
                  const char* service_name = kServiceName);
bool service_available(const char* service_name = kServiceName);

}  // namespace asteroid::ipc
