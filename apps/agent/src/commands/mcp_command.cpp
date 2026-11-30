#include "wingman/runtime/commands/mcp_command.hpp"

#include "wingman/mcp/mcp_server.hpp"
#include "wingman/version.hpp"

#include <iostream>

namespace wingman::runtime::commands {

int mcpCommand(const std::vector<std::string>& tail) {
    if (!tail.empty()) {
        std::cerr << "Error: mcp does not accept arguments\n";
        return 1;
    }

    // serverInfo.version uses plain semver (WINGMAN_VERSION_FULL/STRING carry display suffixes,
    // unsuitable for a machine-readable field).
    wingman::mcp::McpServer server("wingman", WINGMAN_VERSION);
    server.run(std::cin, std::cout);
    return 0;
}

} // namespace wingman::runtime::commands
