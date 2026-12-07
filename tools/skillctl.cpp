#include "asteroid/ipc/protocol.hpp"
#include "asteroid/ipc/qnx_client.hpp"

#include <iostream>
#include <string>
#include <string_view>

int main(int argc, char** argv) {
    if (argc < 2 || argc > 6) {
        std::cerr << "usage: asteroid_skillctl <install|remove|list|catalog|start|stop|status|goal|goal-json|goal-status> [arguments]\n";
        return 2;
    }
    const std::string_view command(argv[1]);
    asteroid::ipc::Operation operation{};
    bool needs_argument = true;
    std::string goal_payload;
    if (command == "install") operation = asteroid::ipc::Operation::skill_install;
    else if (command == "remove") operation = asteroid::ipc::Operation::skill_remove;
    else if (command == "list") { operation = asteroid::ipc::Operation::skill_list; needs_argument = false; }
    else if (command == "catalog") operation = asteroid::ipc::Operation::skill_goal_catalog;
    else if (command == "start") operation = asteroid::ipc::Operation::skill_start;
    else if (command == "stop") operation = asteroid::ipc::Operation::skill_stop;
    else if (command == "status") operation = asteroid::ipc::Operation::skill_status;
    else if (command == "goal" && argc == 5) {
        operation = asteroid::ipc::Operation::skill_goal_dispatch;
        goal_payload = std::string(argv[2]) + "|" + argv[3] + "|" + argv[4];
    } else if (command == "goal-json" && argc == 6) {
        operation = asteroid::ipc::Operation::skill_goal_dispatch_json;
        goal_payload = std::string(argv[2]) + "|" + argv[3] + "|" + argv[4] + "|" + argv[5];
    } else if (command == "goal-status" && argc == 4) {
        operation = asteroid::ipc::Operation::skill_goal_status;
        goal_payload = std::string(argv[2]) + "|" + argv[3];
    }
    else if (command == "shutdown") { operation = asteroid::ipc::Operation::shutdown; needs_argument = false; }
    else {
        std::cerr << "unknown command\n";
        return 2;
    }
    const bool goal_command = command == "goal" || command == "goal-json" || command == "goal-status";
    if (command == "catalog") {
        if (argc != 2 && argc != 3) {
            std::cerr << "catalog accepts an optional next_after skill ID\n";
            return 2;
        }
        needs_argument = argc == 3;
    } else if (command == "goal-json" && goal_payload.size() >= asteroid::ipc::kPayloadCapacity) {
        std::cerr << "goal JSON payload exceeds IPC capacity\n";
        return 2;
    } else if (!goal_command && ((needs_argument && argc != 3) || (!needs_argument && argc != 2))) {
        std::cerr << "command has the wrong number of arguments\n";
        return 2;
    }
    const std::string_view payload = goal_command ? std::string_view(goal_payload) :
        (needs_argument ? std::string_view(argv[2]) : std::string_view{});
    asteroid::ipc::Response response{};
    if (!asteroid::ipc::send_request(operation, payload, response,
                                     asteroid::ipc::kSkillManagerServiceName)) return 1;
    std::cout.write(response.payload, response.payload_size);
    std::cout << '\n';
    return response.status == static_cast<std::uint32_t>(asteroid::ipc::Status::ok) ? 0 : 1;
}
