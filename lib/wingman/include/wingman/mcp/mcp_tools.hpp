#pragma once

// MCP tools implementation layer: parameter validation and capability dispatch for the 7 tools. Decoupled from the
// protocol layer — McpServer only looks tools up by name; unit tests call callTool directly (with mock backends injected).
//
// Capability degradation policy (missing dependencies produce explicit errors, never silent fallback):
// - UIA family (uia_tree/uia_find/uia_click/uia_action): platform without a UIA backend
//   (Linux factory returns nullptr) → isError "not supported", never pretend success.
// - screen_shot: non-vision build (no OpenCV) → isError.
// - input_click/script_run: available on all platforms (default IInput backend / Lua engine factory).

#include <nlohmann/json.hpp>

#include <optional>
#include <string>

namespace wingman {

class IUIAManager;
class ScriptManager;
namespace platform {
class IInput;
}

namespace mcp {

// Backend injection seam: fields left as nullptr = use production singletons (wingman::uia() facade /
// defaultSharedInput() / local ScriptManager). Tests inject mocks.
struct ToolContext {
    IUIAManager* uiaManager = nullptr;
    platform::IInput* input = nullptr;
    ScriptManager* scriptManager = nullptr;
};

// Execute a tool call. A known tool returns a CallToolResult shape: success is
// {content:[...]}; an in-tool failure has the same shape + isError:true (the protocol layer does not turn it into an error).
// An unknown toolName returns nullopt, which the protocol layer turns into -32602.
std::optional<nlohmann::json> callTool(const std::string& name,
                                       const nlohmann::json& args,
                                       const ToolContext& ctx);

} // namespace mcp
} // namespace wingman
