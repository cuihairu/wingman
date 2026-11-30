#pragma once

#include "wingman/script/iscript_engine.hpp"

namespace wingman {
namespace script {
namespace modules {

// Machine learning module: binds ModelEngine instances by ID handle (multi-model).
// Exposes model management and inference APIs (providers/loadModel/unload/isLoaded/inputs/outputs/run).
// detect/classify to be added once ModelHelpers::detectObjects and image loading support land.
ModuleDescriptor createMlModule();

// Releases all ModelEngine instances on engine shutdown.
void cleanupMlModule();

} // namespace modules
} // namespace script
} // namespace wingman
