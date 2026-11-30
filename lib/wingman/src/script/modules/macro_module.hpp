#pragma once

#include "wingman/script/iscript_engine.hpp"

namespace wingman {
class MacroRecorder;
} // namespace wingman

namespace wingman {
namespace script {
namespace modules {

ModuleDescriptor createMacroModule();

// Dependency-inversion injection point: the runtime injects the MacroRecorder
// instance it holds at startup, so wingman.macro.* and RPC macro.* operate on the
// same instance, avoiding double-instance conflicts.
// When not injected (e.g. single-script CLI mode) the module lazily creates a default instance.
void setGlobalRecorder(MacroRecorder* recorder);

// Called on engine shutdown to release the module's internal default instance.
void cleanupMacroModule();

} // namespace modules
} // namespace script
} // namespace wingman
