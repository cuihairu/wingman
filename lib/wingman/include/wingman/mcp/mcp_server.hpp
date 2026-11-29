#pragma once

// MCP (Model Context Protocol) stdio server: newline-delimited JSON-RPC 2.0.
// Launched by the wingman-agent mcp subcommand and connected locally over stdio by AI clients
// (Claude Code / Cursor / Hermes). stdout may only carry JSON-RPC frames — all logs go to stderr (the spdlog sink
// is reconfigured at the wiring point). Protocol facts verified against local @modelcontextprotocol/sdk types.js:
// tool execution failure returns result.isError=true (the LLM needs to see the error and correct itself); only an
// unknown tool / malformed request is a protocol-level error; version negotiation echoes a supported requested version,
// otherwise it falls back to the server's latest.

#include <nlohmann/json.hpp>

#include "wingman/mcp/mcp_tools.hpp"

#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace wingman::mcp {

// Single-frame handling: request → response frame. Notifications / frames without an id return nullopt (no reply).
// Used by the run() main loop and callable directly from unit tests.
using MessageHandler = std::optional<nlohmann::json>(const nlohmann::json& request);

class McpServer {
public:
    // toolsContext: tool backend injection seam (test mocks); fields left at nullptr =
    // production singletons (uia() facade / defaultSharedInput() / local ScriptManager).
    McpServer(std::string serverName, std::string serverVersion,
              ToolContext toolsContext = {});

    // Single-frame dispatch (see the MessageHandler comment). Invalid / missing method → -32600;
    // unknown method → -32601; tools/call with an unknown tool → -32602.
    std::optional<nlohmann::json> handleMessage(const nlohmann::json& request);

    // stdio main loop: read line by line (tolerate trailing \r, skip empty lines with zero output), reply to bad JSON lines with
    // -32700 (id:null), write responses as single lines and flush after each; return on EOF. Single-threaded —
    // tool implementations rely on this premise (the element handle registry has no lock).
    void run(std::istream& in, std::ostream& out);

private:
    nlohmann::json handleInitialize(const nlohmann::json& request);
    nlohmann::json handleToolsList();
    std::optional<nlohmann::json> handleToolsCall(const nlohmann::json& request);

    std::string serverName_;
    std::string serverVersion_;
    ToolContext toolsContext_;
};

// The 7 tool descriptions of tools/list (name/description/inputSchema). tools is a standalone function decoupled from the
// server: tests can assert on the catalog surface independently.
std::vector<nlohmann::json> toolCatalog();

} // namespace wingman::mcp
