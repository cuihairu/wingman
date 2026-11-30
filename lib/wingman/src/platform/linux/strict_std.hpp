#pragma once

// `linux` (as well as `unix`) is a macro predefined by GCC/Clang in non-strict
// mode (gnu++*), which turns namespace wingman::platform::linux into the
// illegal `namespace ...::1`.
// This library requires strict standard mode: CMake already sets
// CMAKE_CXX_EXTENSIONS OFF (-std=c++23); if the #error below fires, the current
// build was compiled with GNU extensions enabled.
// Normative reference: docs/platform-abstraction-design.md §8.2.
#ifdef linux
#error "wingman requires strict -std (e.g. -std=c++23 / CMAKE_CXX_EXTENSIONS OFF): 'linux' is a predefined macro under gnu++* that breaks namespace wingman::platform::linux"
#endif
