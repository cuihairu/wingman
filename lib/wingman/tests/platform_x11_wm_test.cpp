#if defined(__linux__)

#include "platform_x11_test_common.hpp"

// ========== Real WM integration (self-started Xvfb + openbox child) ==========
//
// The window cases above run on a WM-less Xvfb and simulate a WM via root-property writes from the test
// process; from here on an independent Xvfb + openbox verifies paths that must be honored asynchronously by a
// real WM: XIconifyWindow iconification (unmap + _NET_WM_STATE_HIDDEN), _NET_WM_STATE messages (atomic maximize/
// restore state toggling), _NET_ACTIVE_WINDOW messages (activate → foreground focus), and the WM's own
// _NET_CLIENT_LIST (enumerate without manual property writes). If Xvfb / openbox are missing it skips
// gracefully (runtime optional dependency, same as the xclip precedent).
// The environment fully spins up and tears itself down: a dedicated display number (serialized with flock,
// preventing ctest -j parallel collisions) + child PDEATHSIG kills with the test process, without touching
// other X11 cases on the shared DISPLAY.

namespace {

bool xvfbAvailable() {
    static const bool cached = std::system("command -v Xvfb >/dev/null 2>&1") == 0;
    return cached;
}

bool openboxAvailable() {
    static const bool cached = std::system("command -v openbox >/dev/null 2>&1") == 0;
    return cached;
}

// Polls until the asynchronous condition holds (a real WM honors iconification/maximization/activate asynchronously)
bool pollUntil(const std::function<bool()>& predicate, int timeoutMs, int intervalMs = 50) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(intervalMs));
    }
    return predicate();
}

// RAII environment for the self-started Xvfb + openbox. The display-number probe and child-process lifetime
// hold a dedicated flock (the same pattern as the window/clipboard locks but a different lock face) for the
// whole time, serializing WM cases running ctest -j across processes. The destructor tears down WM → server
// (TERM first to give Xvfb a chance to clean up its socket, then SIGKILL as a fallback after 1s).
//
// Self-healing retry: the foreign-connection race inside openbox's startup window (see trySetup) is occasional
// under high load and cannot be root-caused away, but a quiet settling period plus low-frequency probing has
// driven the probability close to zero, with residual failures handled by a full rebuild — any link in the
// setup chain is torn down cleanly and retried with a new display number; an ownership check (lock-file pid
// comparison) cuts off the "display is actually answered by a stale server" case before openbox starts.
class WmEnvironment {
public:
    WmEnvironment() {
        lockFd_ = ::open("/tmp/wingman_test_x11_wm.lock", O_RDONLY | O_CREAT, 0666);
        if (lockFd_ != -1) {
            while (::flock(lockFd_, LOCK_EX) != 0 && errno == EINTR) {}
        }
        for (int attempt = 0; attempt < 2 && !ready_; ++attempt) {
            trySetup(attempt == 0 ? -1 : displayNumber_);
        }
    }
    ~WmEnvironment() {
        if (displaySet_) {
            if (oldDisplay_) {
                ::setenv("DISPLAY", oldDisplay_->c_str(), 1);
            } else {
                ::unsetenv("DISPLAY");
            }
        }
        teardownChildren();
        if (lockFd_ != -1) {
            ::flock(lockFd_, LOCK_UN);
            ::close(lockFd_);
        }
    }

    WmEnvironment(const WmEnvironment&) = delete;
    WmEnvironment& operator=(const WmEnvironment&) = delete;

    bool valid() const { return ready_; }
    const std::string& failReason() const { return failReason_; }

private:
    // One full setup: pick display → start Xvfb → verify ownership → start openbox → canary verifies
    // the WM truly manages windows. Any link failing returns immediately (the child is torn down by the
    // ctor before retry). exclude is the display number that failed last round and is avoided on retry.
    void trySetup(int exclude) {
        teardownChildren();  // on the retry path, first clear last round's leftovers (no-op on the first round)
        displayNumber_ = probeDisplayNumber(exclude);
        if (displayNumber_ < 0) {
            failReason_ = "no free X display number in 20..90";
            return;
        }
        std::snprintf(display_, sizeof(display_), ":%d", displayNumber_);

        char xvfbArg0[] = "Xvfb";
        char screenArg[] = "-screen";
        char screenNum[] = "0";
        char screenSpec[] = "1280x800x24";
        char* xvfbArgv[] = {xvfbArg0, display_, screenArg, screenNum, screenSpec, nullptr};
        xvfbPid_ = spawn(xvfbArgv, nullptr);
        if (!childAlive(xvfbPid_)) {
            failReason_ = "Xvfb failed to start";
            return;
        }
        if (!pollUntil([this] { return displayAccepts(); }, 5000)) {
            failReason_ = "Xvfb did not become ready within 5s";
            return;
        }
        // Ownership check: the lock file holds the pid written by the X server itself. If :N is actually answered
        // by a stale old server (the one displayAccepts connected to), this process's Xvfb will fail to bind —
        // if the pid does not match, switch numbers and retry, so openbox never connects to a dying connection
        if (!displayOwnedBy(xvfbPid_)) {
            failReason_ = "display answered by a stale X server (lock pid mismatch)";
            return;
        }

        char openboxArg0[] = "openbox";
        char* openboxArgv[] = {openboxArg0, nullptr};
        openboxPid_ = spawn(openboxArgv, display_);
        if (!childAlive(openboxPid_)) {
            failReason_ = "openbox failed to start";
            return;
        }
        // openbox's startup window (connect + EWMH registration + grab init, sub-second) is
        // sensitive to foreign connections/disconnects on the server: under high load a probe connection's
        // disconnect races its re-establishment, so openbox either dies at setup ("Failed to open the display")
        // or the server drops it out of event dispatch — the process lives, _NET_SUPPORTING_WM_CHECK is written,
        // but MapRequest is never delivered (idle root redirection, socket Recv-Q=0), and the canary hangs at
        // IsUnmapped until timeout. Measured: polling with disconnects at a 50ms interval fails ~40% of the time;
        // now it sleeps 600ms after spawn, then probes at 0/45 with a 500ms interval — first settle over the startup
        // window, and widen the interval to shrink the residual race surface; an openbox that dies mid-startup is also
        // detected here and triggers a swap-to-a-new-round rebuild
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        if (!pollUntil([this] { return wmRegistered(); }, 5000, 500)) {
            failReason_ = childAlive(openboxPid_)
                ? "openbox did not register (_NET_SUPPORTING_WM_CHECK absent) within 5s"
                : "openbox died during startup";
            return;
        }

        // Canary window: between openbox writing _NET_SUPPORTING_WM_CHECK (EWMH init) and
        // actually entering the event loop there is trailing startup work like font/Xft loading — during
        // which MapRequest goes unhandled and the first mapped window hangs. The canary absorbs this warmup
        // into the environment construction, so test windows mapped afterward are handled immediately and
        // assertion polls stay tight. A healthy environment finishes in under a second; failure to manage
        // within 8s means the WM is wedged (holding a dead connection), so hand it to the upper layer to swap numbers and rebuild
        if (!waitForWmManaging()) {
            failReason_ = "openbox did not start managing windows within 8s";
            return;
        }

        // Test body and the wingman backend discover this environment via the DISPLAY env var; it is restored at destruction
        if (const char* old = ::getenv("DISPLAY")) oldDisplay_ = old;
        ::setenv("DISPLAY", display_, 1);
        displaySet_ = true;
        std::cerr << "[wm-env] using display " << display_
                  << " (xvfb=" << xvfbPid_ << " openbox=" << openboxPid_ << ")\n";
        ready_ = true;
    }

    // Pick a free display number (free requires both the socket and lock file to be absent; the lock is the X
    // server's mutual-exclusion credential and exists before the socket, so probing only the socket would miss
    // a server that holds the number but is not listening)
    int probeDisplayNumber(int exclude) const {
        for (int candidate = 90; candidate >= 20; --candidate) {
            if (candidate == exclude) continue;
            char socketPath[64], lockPath[32];
            std::snprintf(socketPath, sizeof(socketPath), "/tmp/.X11-unix/X%d", candidate);
            std::snprintf(lockPath, sizeof(lockPath), "/tmp/.X%d-lock", candidate);
            if (::access(socketPath, F_OK) != 0 && ::access(lockPath, F_OK) != 0) {
                return candidate;
            }
        }
        return -1;
    }

    // /tmp/.X<n>-lock has the X server write its own pid at startup (before the listening socket).
    // Read and compare pids to confirm the server currently answering :N is this process
    bool displayOwnedBy(pid_t expected) const {
        char lockPath[32];
        std::snprintf(lockPath, sizeof(lockPath), "/tmp/.X%d-lock", displayNumber_);
        FILE* f = ::fopen(lockPath, "r");
        if (!f) return false;
        char buf[32] = {};
        const size_t n = ::fread(buf, 1, sizeof(buf) - 1, f);
        ::fclose(f);
        return n > 0 && std::strtol(buf, nullptr, 10) == static_cast<long>(expected);
    }

    void teardownChildren() {
        terminateChild(openboxPid_);
        openboxPid_ = -1;
        terminateChild(xvfbPid_);
        xvfbPid_ = -1;
    }

    // fork + exec: the child's PDEATHSIG dies with the parent (so a test crash cannot leak Xvfb/openbox),
    // and output is redirected to a log file (inspectable at /tmp/wingman_wm_child.log on WM startup failure)
    pid_t spawn(char* const argv[], const char* childDisplay) {
        pid_t pid = ::fork();
        if (pid != 0) return pid;  // parent process; -1 is surfaced by childAlive
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (::getppid() == 1) ::_exit(127);  // window where the parent died before prctl ran
        if (childDisplay) ::setenv("DISPLAY", childDisplay, 1);
        const int log = ::open("/tmp/wingman_wm_child.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (log != -1) {
            ::dup2(log, STDOUT_FILENO);
            ::dup2(log, STDERR_FILENO);
        }
        ::execvp(argv[0], argv);
        ::_exit(127);
    }

    static bool childAlive(pid_t pid) {
        if (pid <= 0) return false;
        return ::waitpid(pid, nullptr, WNOHANG) == 0;
    }

    static void terminateChild(pid_t pid) {
        if (pid <= 0) return;
        ::kill(pid, SIGTERM);
        for (int i = 0; i < 20; ++i) {  // wait up to 1s for TERM to take effect (Xvfb cleans up its socket)
            if (::waitpid(pid, nullptr, WNOHANG) == pid) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        ::kill(pid, SIGKILL);
        ::waitpid(pid, nullptr, 0);
    }

    bool displayAccepts() const {
        Display* d = XOpenDisplay(display_);
        if (!d) return false;
        XCloseDisplay(d);
        return true;
    }

    // openbox readiness flag: a WM that takes over SubstructureRedirect writes
    // _NET_SUPPORTING_WM_CHECK on the root window (probed on a separate connection, without touching the test process environment)
    bool wmRegistered() const {
        Display* d = XOpenDisplay(display_);
        if (!d) return false;
        Atom actualType;
        int actualFormat;
        unsigned long nItems, bytesAfter;
        unsigned char* data = nullptr;
        const Atom check = XInternAtom(d, "_NET_SUPPORTING_WM_CHECK", False);
        bool registered = false;
        if (XGetWindowProperty(d, DefaultRootWindow(d), check, 0, 1, False,
                               XA_WINDOW, &actualType, &actualFormat,
                               &nItems, &bytesAfter, &data) == Success && data) {
            registered = (nItems > 0);
            XFree(data);
        }
        XCloseDisplay(d);
        return registered;
    }

    // Map a canary window and wait for it to appear in the WM-maintained _NET_CLIENT_LIST (dedicated probe
    // connection, so the test process environment stays clean; the canary is destroyed after use). Same ICCCM-compliant
    // properties as WmTestWindow — openbox neglects bare windows lacking WM_HINTS/WM_NORMAL_HINTS
    bool waitForWmManaging() {
        Display* d = XOpenDisplay(display_);
        if (!d) return false;
        const Window canary = XCreateSimpleWindow(d, DefaultRootWindow(d),
                                                  0, 0, 64, 48, 0, 0, 0);
        XWMHints wmHints{};
        wmHints.flags = InputHint | StateHint;
        wmHints.input = True;
        wmHints.initial_state = NormalState;
        XSetWMHints(d, canary, &wmHints);
        XSizeHints sizeHints{};
        sizeHints.flags = PPosition | PSize;
        sizeHints.x = 0;
        sizeHints.y = 0;
        sizeHints.width = 64;
        sizeHints.height = 48;
        XSetNormalHints(d, canary, &sizeHints);
        XMapWindow(d, canary);
        XFlush(d);
        const bool managed = pollUntil([&] { return listContains(d, canary); }, 8000);
        XDestroyWindow(d, canary);
        XFlush(d);
        XCloseDisplay(d);
        return managed;
    }

    static bool listContains(Display* d, Window target) {
        Atom actualType;
        int actualFormat;
        unsigned long nItems, bytesAfter;
        unsigned char* data = nullptr;
        const Atom list = XInternAtom(d, "_NET_CLIENT_LIST", False);
        bool found = false;
        if (XGetWindowProperty(d, DefaultRootWindow(d), list, 0, 64, False,
                               XA_WINDOW, &actualType, &actualFormat,
                               &nItems, &bytesAfter, &data) == Success && data) {
            const auto* windows = reinterpret_cast<const Window*>(data);
            for (unsigned long i = 0; i < nItems; ++i) {
                if (windows[i] == target) {
                    found = true;
                    break;
                }
            }
            XFree(data);
        }
        return found;
    }

    int displayNumber_ = -1;
    char display_[16] = {};
    pid_t xvfbPid_ = -1;
    pid_t openboxPid_ = -1;
    int lockFd_ = -1;
    bool ready_ = false;
    bool displaySet_ = false;
    std::string failReason_;
    std::optional<std::string> oldDisplay_;
};

// Test window under a real WM: only create/name/map it, no root-property writes — the WM maintains
// _NET_CLIENT_LIST / _NET_ACTIVE_WINDOW itself, and manual writes would conflict with WM state.
class WmTestWindow {
public:
    WmTestWindow(int x, int y, int width, int height, const char* title) {
        display_ = openX11Display(nullptr);  // WmEnvironment has already set DISPLAY
        if (!display_) return;
        window_ = XCreateSimpleWindow(display_, DefaultRootWindow(display_),
                                      x, y, width, height, 0, 0, 0);
        XStoreName(display_, window_, title);
        XClassHint hint;
        hint.res_name = const_cast<char*>("wingman-wm-test");
        hint.res_class = const_cast<char*>("WingmanWmTest");
        XSetClassHint(display_, window_, &hint);
        // ICCCM compliance: openbox neglects bare Xlib windows lacking WM_HINTS (initial state) / WM_NORMAL_HINTS
        // (observed unmanaged for 15s+; compliant clients like xmessage are managed immediately)
        XWMHints wmHints{};
        wmHints.flags = InputHint | StateHint;
        wmHints.input = True;
        wmHints.initial_state = NormalState;
        XSetWMHints(display_, window_, &wmHints);
        XSizeHints sizeHints{};
        sizeHints.flags = PPosition | PSize;
        sizeHints.x = x;
        sizeHints.y = y;
        sizeHints.width = width;
        sizeHints.height = height;
        XSetNormalHints(display_, window_, &sizeHints);
        XMapWindow(display_, window_);
        XFlush(display_);
    }

    ~WmTestWindow() {
        if (!display_) return;
        if (window_ != 0) {
            XDestroyWindow(display_, window_);
            XFlush(display_);
        }
        XCloseDisplay(display_);
    }

    WmTestWindow(const WmTestWindow&) = delete;
    WmTestWindow& operator=(const WmTestWindow&) = delete;

    bool valid() const { return display_ != nullptr && window_ != 0; }
    wingman::WindowHandle handle() const { return window_; }

private:
    Display* display_ = nullptr;
    Window window_ = 0;
};

} // namespace

TEST(X11WmIntegrationTest, MinimizeAndShowRoundtrip) {
    if (!xvfbAvailable() || !openboxAvailable()) {
        GTEST_SKIP() << "Xvfb/openbox not installed — real WM integration is a runtime optional dependency";
    }
    WmEnvironment env;
    ASSERT_TRUE(env.valid()) << env.failReason();
    // isMinimized is not exported by the top-level facade, so query the platform backend directly (as in X11WindowPlatformFeatures)
    auto backend = wingman::platform::linux::createX11Window();

    WmTestWindow win(30, 40, 300, 200, "Wingman WM Minimize Window");
    ASSERT_TRUE(win.valid());
    // The WM honors the map asynchronously, making the window viewable
    ASSERT_TRUE(pollUntil([&] { return wingman::Window::isVisible(win.handle()); }, 3000));
    EXPECT_FALSE(backend->isMinimized(win.handle()));

    // XIconifyWindow → WM iconifies: unmap + write _NET_WM_STATE_HIDDEN
    EXPECT_TRUE(wingman::Window::minimize(win.handle()));
    EXPECT_TRUE(pollUntil([&] { return !wingman::Window::isVisible(win.handle()); }, 3000));
    EXPECT_TRUE(backend->isMinimized(win.handle()));

    // XMapWindow → WM de-iconifies (show/hide are backend methods, not exported by the facade)
    EXPECT_TRUE(backend->show(win.handle()));
    EXPECT_TRUE(pollUntil([&] { return wingman::Window::isVisible(win.handle()); }, 3000));
    EXPECT_FALSE(backend->isMinimized(win.handle()));
}

TEST(X11WmIntegrationTest, MaximizeRestoreRoundtrip) {
    if (!xvfbAvailable() || !openboxAvailable()) {
        GTEST_SKIP() << "Xvfb/openbox not installed — real WM integration is a runtime optional dependency";
    }
    WmEnvironment env;
    ASSERT_TRUE(env.valid()) << env.failReason();
    auto backend = wingman::platform::linux::createX11Window();

    WmTestWindow win(50, 60, 200, 120, "Wingman WM Maximize Window");
    ASSERT_TRUE(win.valid());
    ASSERT_TRUE(pollUntil([&] { return wingman::Window::isVisible(win.handle()); }, 3000));

    // maximize() sends _NET_WM_STATE MAXIMIZED_HORZ (product semantics request horizontal only),
    // and openbox writes the state atom and widens the window to the work area once it honors it
    const auto before = wingman::Window::getBounds(win.handle());
    EXPECT_TRUE(wingman::Window::maximize(win.handle()));
    EXPECT_TRUE(pollUntil([&] { return backend->isMaximized(win.handle()); }, 3000));
    const auto maximized = wingman::Window::getBounds(win.handle());
    EXPECT_GT(maximized.width, before.width);

    EXPECT_TRUE(wingman::Window::restore(win.handle()));
    EXPECT_TRUE(pollUntil([&] { return !backend->isMaximized(win.handle()); }, 3000));
}

TEST(X11WmIntegrationTest, ActivateForegroundAndEnumerate) {
    if (!xvfbAvailable() || !openboxAvailable()) {
        GTEST_SKIP() << "Xvfb/openbox not installed — real WM integration is a runtime optional dependency";
    }
    WmEnvironment env;
    ASSERT_TRUE(env.valid()) << env.failReason();

    WmTestWindow win(10, 10, 220, 140, "Wingman WM Active Window");
    ASSERT_TRUE(win.valid());

    // The WM maintains _NET_CLIENT_LIST itself: after mapping, the window can be enumerated/found without manual property writes
    ASSERT_TRUE(pollUntil(
        [&] { return wingman::Window::find("WM Active") == win.handle(); }, 3000));

    // _NET_ACTIVE_WINDOW message → the WM sets focus and updates the root property; isForeground/getForeground
    // read exactly this WM-maintained state
    EXPECT_TRUE(wingman::Window::activate(win.handle()));
    EXPECT_TRUE(pollUntil([&] { return wingman::Window::isForeground(win.handle()); }, 3000));
    EXPECT_EQ(wingman::Window::getForeground(), win.handle());
}


#endif // __linux__
