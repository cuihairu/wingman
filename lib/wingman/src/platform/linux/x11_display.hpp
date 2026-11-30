#pragma once
#if defined(__linux__)

#include <X11/Xlib.h>

#include <chrono>
#include <thread>

// Internal helper for local (Linux/X11) use: retry XOpenDisplay on transient failures.
//
// Root cause (2026-09-27 platform_x11_test flake fix round, confirmed from both
// sides with strace on the client and Xvfb): in the window right after a previous
// local client disconnects and a new connection arrives immediately, the X server
// drops the new connection during accept — after reading SO_PEERCRED and
// /proc/<pid>/cmdline it shuts down without even reading the setup request
// (matching the cleanup race in Xorg os/access.c's pid-cached local credentials
// / ComputeLocalClient path after the previous client disconnects). On the client
// side this shows up as XOpenDisplay returning NULL, while an immediate second
// open succeeds. CPU oversubscription amplifies the hit rate: a bare open→close
// loop failed 11/3000 times at load≈40, and all 11 retries succeeded; a single
// test (facade open immediately after closing a probe connection) was red about
// 1 in 4 runs.
//
// This is not a caller timing error — any open in the same process can hit it,
// and the failure is transient, so retrying is the only deterministic fix.
// Default worst case is 6×20ms, paid only on the real failure path.
namespace wingman::platform::linux {

inline Display* openX11Display(const char* display_name = nullptr,
                               int attempts = 6,
                               int backoff_us = 20000) {
    for (int i = 0; i < attempts; ++i) {
        if (Display* display = XOpenDisplay(display_name)) {
            return display;
        }
        if (i + 1 < attempts) {
            std::this_thread::sleep_for(std::chrono::microseconds(backoff_us));
        }
    }
    return nullptr;
}

} // namespace wingman::platform::linux

#endif // __linux__
