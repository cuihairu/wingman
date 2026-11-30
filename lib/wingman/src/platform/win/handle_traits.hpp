#pragma once

// Opaque window handle <-> native HWND conversion (the single choke point).
// Since platform::WindowHandle is unified as uint64_t across platforms, every
// Win32 API call must go through here first: HWND is an opaque pointer, so it
// is relayed via uintptr_t before becoming an integer, avoiding a direct
// reinterpret_cast between pointer and integer (the MSVC narrowing-warning
// family) while preserving every bit of the handle on 64-bit. opaqueHwnd does
// the same in reverse.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include <cstdint>

#include "wingman/platform/platform_types.hpp"

namespace wingman::platform::win {

inline HWND nativeHwnd(WindowHandle handle) {
    return reinterpret_cast<HWND>(static_cast<uintptr_t>(handle));
}

inline WindowHandle opaqueHwnd(HWND hwnd) {
    return static_cast<WindowHandle>(reinterpret_cast<uintptr_t>(hwnd));
}

} // namespace wingman::platform::win
