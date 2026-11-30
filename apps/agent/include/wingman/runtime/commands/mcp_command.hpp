#pragma once

#include <string>
#include <vector>

namespace wingman::runtime::commands {

/// Run the MCP server over the stdio transport (newline-delimited JSON-RPC
/// 2.0), reading and writing std::cin/std::cout, returning on EOF. The tail
/// argument must be empty (validated in the cli dispatch layer).
/// stdout must carry JSON-RPC frames only — in mcp mode main already
/// redirects logs to stderr.
int mcpCommand(const std::vector<std::string>& tail);

} // namespace wingman::runtime::commands
