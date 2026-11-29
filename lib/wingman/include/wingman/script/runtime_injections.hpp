#pragma once

// Dependency-inversion injection points from the runtime into script
// modules. These declarations live in a public header so apps/agent can
// inject its own instances into the script modules at startup, letting
// wingman.<module>.* and RPC.<module>.* share the same instances.
// The declarations correspond to the implementations in
// macro_module.cpp / script_module.cpp.

namespace wingman {
class MacroRecorder;
class ScriptManager;
} // namespace wingman

namespace wingman {
namespace script {
namespace modules {

// Inject a MacroRecorder instance for wingman.macro.* (shared with RPC
// macro.*). When not injected, the module lazily creates a default instance.
void setGlobalRecorder(MacroRecorder* recorder);

} // namespace modules

// Inject a ScriptManager instance for wingman.script.*.
// Lazy lookup: not accessed during registration, avoiding the
// ScriptManager <-> ScriptEngine circular dependency.
void setScriptManager(ScriptManager* manager);

} // namespace script
} // namespace wingman
