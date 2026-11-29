#pragma once

#include "wingman/screen.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace wingman {

// Cross-platform opaque window handle: Windows HWND / X11 Window / macOS
// windowID are all carried as a 64-bit integer (same convention as
// platform/platform_types.hpp); conversion to/from native handles is
// concentrated in each platform backend (src/platform/ partitions) so the
// common layer never exposes platform types.
using WindowHandle = uint64_t;

struct WindowInfo {
    WindowHandle handle;
    std::string title;
    Rect bounds;
    bool isForeground;

    WindowInfo() : handle(0), isForeground(false) {}
};

class Window {
public:
    // === Find window ===

    // Find window by title (partial match)
    static WindowHandle find(const std::string& title);

    // Find all windows matching title
    static std::vector<WindowHandle> findAll(const std::string& title);

    // Get foreground window
    static WindowHandle getForeground();

    // Get all window list
    static std::vector<WindowInfo> enumerate();

    // === Window operations ===

    // Activate window (set as foreground)
    static bool activate(WindowHandle hwnd);

    // Minimize window
    static bool minimize(WindowHandle hwnd);

    // Maximize window
    static bool maximize(WindowHandle hwnd);

    // Restore window
    static bool restore(WindowHandle hwnd);

    // Close window
    static bool close(WindowHandle hwnd);

    // === Window information ===

    // Get window title
    static std::string getTitle(WindowHandle hwnd);

    // Get window bounds
    static Rect getBounds(WindowHandle hwnd);

    // Set window position and size
    static bool setBounds(WindowHandle hwnd, const Rect& bounds);

    // Check if window is valid
    static bool isValid(WindowHandle hwnd);

    // Check if window is in foreground
    static bool isForeground(WindowHandle hwnd);

    // Check if window is visible
    static bool isVisible(WindowHandle hwnd);

    // === Move window ===

    // Move window to specified position
    static bool move(WindowHandle hwnd, int x, int y);

    // Resize window
    static bool resize(WindowHandle hwnd, int width, int height);

    // === Utility functions ===

    // Handle -> stable integer key (consumed by watcher/map). Windows' HWND
    // is an opaque pointer; the reinterpret_cast conversion is confined to
    // the implementation layer, keeping call sites platform-neutral.
    static uint64_t key(WindowHandle hwnd);

    // Inverse of key() (restore a handle from an RPC/script payload round-trip).
    static WindowHandle fromKey(uint64_t key);

    // Wait for window to appear
    static bool waitFor(const std::string& title, int timeoutMs = 5000);

    // Wait for window to close
    static bool waitClose(const std::string& title, int timeoutMs = 5000);
};

} // namespace wingman
