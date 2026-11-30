// Thin-layer interface for the clipboard platform factory: each platform
// directory exports createPlatformClipboard() (which performs initialize
// internally and returns nullptr on failure or when no backend exists).
// Platform branching is converged by CMake selecting sources per directory;
// this header and its call sites keep zero platform macros (thin-layer
// discipline, see docs/platform-abstraction-design.md §8).
#pragma once

#include <memory>

namespace wingman::platform {

class IClipboard;

std::unique_ptr<IClipboard> createPlatformClipboard();

} // namespace wingman::platform
