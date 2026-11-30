#pragma once
// XTestInput (injection + query read-back) / top-level Clipboard assembly (X11/xclip backend wiring) /
// top-level Window assembly (X11 window management wiring) / real WM integration (self-started Xvfb + openbox).
// Linux-only compilation; each case GTEST_SKIPs when there is no X display at runtime (headless CI, etc.).
// Local verification: Xvfb -screen 0 1280x800x24 :99 & then DISPLAY=:99 ctest -R X11Platform.
#if defined(__linux__)

#include <gtest/gtest.h>

#include "wingman/platform/screen_factory.hpp"
#include "wingman/platform/input_factory.hpp"
#include "wingman/platform/iscreen.hpp"
#include "wingman/platform/icapture.hpp"
#include "wingman/platform/iinput.hpp"
#include "wingman/platform/iclipboard.hpp"
#include "wingman/platform/iwindow.hpp"
#include "wingman/clipboard.hpp"
#include "wingman/filewatcher.hpp"
#include "wingman/window.hpp"
#include "wingman/script/module_registry.hpp"
#include "wingman/script/iscript_engine.hpp"
#include "clipboard_lock_guard.hpp"
#include "clipboard_poll.hpp"
#include "x11_test_lock.hpp"
#include "platform/linux/x11_display.hpp"  // openX11Display: retries transient accept rejections
#include "wingman/screen.hpp"  // full Bitmap definition (icapture.hpp only forward-declares it)

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>

#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

// The platform factories are exported by x11_factory.cpp (include-unity aggregate TU), with no public header;
// this follows the same forward-declaration pattern as input_factory.cpp / clipboard.cpp.
// gcc defines `linux` as 1 on Linux (legacy macro), so namespace qualification needs an undef (same as x11_factory.cpp)
#undef linux
namespace wingman::platform::linux {
std::unique_ptr<ICapture> createX11Capture(const CaptureConfig& config);
std::unique_ptr<IWindow> createX11Window();
// The inotify backend factory (declared inside filewatcher.cpp, defined in x11_factory.cpp);
// a standalone instance verifies shutdown cleanup — shutting down the FileWatcher singleton would pollute later cases
std::unique_ptr<IFileWatcher> createInotifyFileWatcher();
}

namespace {

using wingman::platform::linux::openX11Display;  // retries transient rejections on disconnect/reconnect (x11_display.hpp)

// XOpenDisplay probe (result cached): cases skip rather than fail when DISPLAY is unset or unreachable.
// The probe itself must resist transient rejection: a false negative here would misjudge the whole fixture
// as having no X and skip everything, swallowing a real regression as green.
bool x11Available() {
    static const bool cached = [] {
        Display* display = openX11Display(nullptr);
        if (!display) {
            return false;
        }
        XCloseDisplay(display);
        return true;
    }();
    return cached;
}

// The X11Clipboard text path is implemented via fork + the external xclip process; xclip is a runtime optional dependency.
bool xclipAvailable() {
    static const bool cached = std::system("command -v xclip >/dev/null 2>&1") == 0;
    return cached;
}

// Window waits adapt to CPU oversubscription (same as the dashboard second-round fix): when a shared
// machine's load is several times its core count, fixed-second anti-hang guards are broken by scheduling
// starvation itself — the guard is reporting the load, not the behavior under test. factor = clamp(load1/nproc, 1, 8).
double x11OversubscriptionFactor() {
    double load = 0.0;
    if (::getloadavg(&load, 1) != 1) {
        return 1.0;
    }
    const long nproc = ::sysconf(_SC_NPROCESSORS_ONLN);
    if (nproc <= 0) {
        return 1.0;
    }
    const double factor = load / static_cast<double>(nproc);
    if (factor < 1.0) return 1.0;
    return factor > 8.0 ? 8.0 : factor;
}

// RAII test window for window cases. Xvfb has no window manager, and the EWMH properties
// (_NET_CLIENT_LIST / _NET_ACTIVE_WINDOW) would normally be maintained by a WM — the test process writes
// root-window properties directly to simulate WM behavior (it is a valid property writer, like a WM).
// The destructor destroys the window and deletes root properties to avoid polluting parallel/later cases
// (properties live with the X server; under gtest PRE_TEST each case runs in its own process).
class TestX11Window {
public:
    TestX11Window(int x, int y, int width, int height, const char* title) {
        display_ = openX11Display(nullptr);
        if (!display_) return;
        Window root = DefaultRootWindow(display_);
        window_ = XCreateSimpleWindow(display_, root, x, y, width, height,
                                      0, 0, 0);  // no border: XMoveWindow positions the outer edge while getBounds reads the content origin; a border adds a 1px offset

        XChangeProperty(display_, window_,
                        XInternAtom(display_, "_NET_WM_NAME", False),
                        XInternAtom(display_, "UTF8_STRING", False), 8,
                        PropModeReplace,
                        reinterpret_cast<const unsigned char*>(title),
                        static_cast<int>(std::strlen(title)));

        XClassHint hint;
        hint.res_name = const_cast<char*>("wingman-test");
        hint.res_class = const_cast<char*>("WingmanTest");
        XSetClassHint(display_, window_, &hint);

        const long pid = static_cast<long>(::getpid());
        XChangeProperty(display_, window_,
                        XInternAtom(display_, "_NET_WM_PID", False),
                        XA_CARDINAL, 32, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(&pid), 1);

        // Simulate the WM maintaining the root client list (the data source for enumerate())
        XChangeProperty(display_, root,
                        XInternAtom(display_, "_NET_CLIENT_LIST", False),
                        XA_WINDOW, 32, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(&window_), 1);

        XMapWindow(display_, window_);
        // XSync rather than XFlush: the facade uses another connection, so cross-connection read-backs
        // (enumerate/getBounds/foreground) must see the window and root properties already committed; XFlush only
        // guarantees dispatch, not server processing, and under load can expose half-initialized state
        // (one of the registered flakes on 2026-09-27)
        XSync(display_, False);
    }

    ~TestX11Window() {
        if (!display_) return;
        if (window_ != 0) {
            Window root = DefaultRootWindow(display_);
            XDestroyWindow(display_, window_);
            // Root properties are global state (flock only guarantees exclusive use during this case), so they must be cleaned up
            XDeleteProperty(display_, root,
                            XInternAtom(display_, "_NET_CLIENT_LIST", False));
            XDeleteProperty(display_, root,
                            XInternAtom(display_, "_NET_ACTIVE_WINDOW", False));
            XSync(display_, False);  // make root-property cleanup immediately visible to later cases (same rationale as the ctor)
        }
        XCloseDisplay(display_);
    }

    TestX11Window(const TestX11Window&) = delete;
    TestX11Window& operator=(const TestX11Window&) = delete;

    bool valid() const { return display_ != nullptr && window_ != 0; }
    wingman::WindowHandle handle() const { return window_; }

    // Simulate the WM making this window foreground (write the root _NET_ACTIVE_WINDOW property)
    void setActive() {
        Window root = DefaultRootWindow(display_);
        XChangeProperty(display_, root,
                        XInternAtom(display_, "_NET_ACTIVE_WINDOW", False),
                        XA_WINDOW, 32, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(&window_), 1);
        XSync(display_, False);  // the facade's other connection must see this property immediately (same ctor rationale)
    }

private:
    Display* display_ = nullptr;
    Window window_ = 0;
};

} // namespace

class X11PlatformTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (!x11Available()) {
            GTEST_SKIP() << "X display unavailable "
                            "(try: Xvfb -screen 0 1280x800x24 :99 & DISPLAY=:99 ctest)";
        }
    }
};


#endif // __linux__
