#pragma once

#include "wingman/script/iscript_engine.hpp"

namespace wingman {
namespace script {
namespace modules {

// Script management module: wraps the runtime's ScriptManager (injected via setScriptManager).
// Queries the global pointer lazily and never touches ScriptManager at registration time,
// avoiding the ScriptManager <-> ScriptEngine circular dependency.
ModuleDescriptor createScriptModule();

} // namespace modules
} // namespace script
} // namespace wingman
