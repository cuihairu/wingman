// Thin platform-query layer for the script manager: environment variable
// reads and file modification times.
// Platform branches are consolidated by CMake per-directory source selection,
// keeping call sites (script_manager.cpp) free of platform macros
// (thin-layer discipline, docs/platform-abstraction-design.md §8).
#pragma once

#include <cstdint>
#include <string>

namespace wingman::platform {

// Read a process environment variable; returns an empty string if unset
std::string readEnvironmentVariable(const std::string& key);

// File last-modified timestamp. Units follow the historical convention:
// Windows milliseconds epoch, POSIX nanoseconds epoch — the differing units
// across platforms are existing behavior (within one platform, reload
// comparisons only compare same-source values).
uint64_t readFileModifiedTime(const std::string& path);

} // namespace wingman::platform
