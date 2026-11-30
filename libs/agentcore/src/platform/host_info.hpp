// Agentcore thin platform layer for identity: hostname lookup differs per platform
// (Windows GetComputerNameA / POSIX uname). Platform branching is confined by CMake
// selecting sources per directory (platform/win/ vs platform/posix/); this header and
// its call sites stay free of platform macros (thin-layer discipline, see
// docs/platform-abstraction-design.md §8).
#pragma once

#include <string>

namespace wingman::runtime::platform {

// Hostname (returns a platform placeholder name on failure)
std::string hostname();

} // namespace wingman::runtime::platform
