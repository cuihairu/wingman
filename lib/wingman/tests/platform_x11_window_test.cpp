#if defined(__linux__)

#include "platform_x11_test_common.hpp"

// ========== Windows (top-level Window assembly regression guard + X11 window management) ==========

TEST_F(X11PlatformTest, WindowEnumerateFindTitle) {
    // Assembly regression guard: the top-level Window was an always-empty stub on non-Windows platforms,
    // with zero consumers of X11Window repo-wide; with X present enumerate/find must yield real results.
    X11ServerLockGuard x11Lock;
    TestX11Window win(30, 40, 220, 150, "Wingman Test Window");
    ASSERT_TRUE(win.valid());
    win.setActive();

    auto all = wingman::Window::enumerate();
    ASSERT_FALSE(all.empty());
    const wingman::WindowInfo* info = nullptr;
    for (const auto& wi : all) {
        if (wi.handle == win.handle()) info = &wi;
    }
    ASSERT_NE(info, nullptr) << "test window missing from enumerate()";
    EXPECT_EQ(info->title, "Wingman Test Window");
    EXPECT_EQ(info->bounds.x, 30);
    EXPECT_EQ(info->bounds.y, 40);
    EXPECT_EQ(info->bounds.width, 220);
    EXPECT_EQ(info->bounds.height, 150);
    EXPECT_TRUE(info->isForeground);

    EXPECT_EQ(wingman::Window::find("Test Window"), win.handle());
    EXPECT_EQ(wingman::Window::find("no-such-window-title"), 0u);
    auto matches = wingman::Window::findAll("Wingman");
    EXPECT_EQ(matches.size(), 1u);
    EXPECT_EQ(wingman::Window::getTitle(win.handle()), "Wingman Test Window");
    EXPECT_EQ(wingman::Window::getForeground(), win.handle());
    // Already present → waitFor is immediately true, no timeout spent
    EXPECT_TRUE(wingman::Window::waitFor("Test Window", 500));
}

// The window-enumeration loop body of the node module's getWindows glue (misc_modules.cpp):
// without X, Window::enumerate() returns an empty array and the loop body has zero coverage; here
// TestX11Window simulates _NET_CLIENT_LIST so the glue loop really executes (2026-09-22 coverage batch 6).
TEST_F(X11PlatformTest, NodeGlueGetWindowsEnumeratesCreatedWindow) {
    X11ServerLockGuard x11Lock;
    TestX11Window win(50, 60, 180, 120, "Wingman Glue GetWindows");
    ASSERT_TRUE(win.valid());

    wingman::script::ModuleDescriptor mod;
    for (auto& m : wingman::script::modules::getAllModules()) {
        if (m.name == "node") { mod = m; break; }
    }
    ASSERT_EQ(mod.name, "node");
    const wingman::script::ModuleDescriptor::FunctionEntry* fn = nullptr;
    for (const auto& f : mod.functions) {
        if (f.name == "getWindows") { fn = &f; break; }
    }
    ASSERT_NE(fn, nullptr);

    const auto arr = (*fn)({});
    ASSERT_TRUE(arr.isArray());
    ASSERT_GE(arr.size(), 1u);
    const wingman::script::ScriptValue* entry = nullptr;
    for (const auto& v : arr.arrayVal) {
        const auto* h = v.get("handle");
        if (h && static_cast<uint64_t>(h->asInt()) == win.handle()) { entry = &v; break; }
    }
    ASSERT_NE(entry, nullptr) << "test window missing from getWindows()";
    EXPECT_EQ(entry->get("title")->asString(), "Wingman Glue GetWindows");
    EXPECT_EQ(entry->get("isForeground")->asBool(), false);
    const auto* bounds = entry->get("bounds");
    ASSERT_NE(bounds, nullptr);
    EXPECT_EQ(bounds->get("x")->asInt(), 50);
    EXPECT_EQ(bounds->get("width")->asInt(), 180);
}

TEST_F(X11PlatformTest, WindowBoundsMoveResize) {
    X11ServerLockGuard x11Lock;
    TestX11Window win(10, 20, 200, 100, "Wingman Move Window");
    ASSERT_TRUE(win.valid());

    EXPECT_TRUE(wingman::Window::isValid(win.handle()));
    EXPECT_TRUE(wingman::Window::isVisible(win.handle()));

    // XMoveWindow/XResizeWindow take effect directly without a WM (verifiable on Xvfb)
    EXPECT_TRUE(wingman::Window::move(win.handle(), 77, 88));
    auto b = wingman::Window::getBounds(win.handle());
    EXPECT_EQ(b.x, 77);
    EXPECT_EQ(b.y, 88);
    EXPECT_EQ(b.width, 200);
    EXPECT_EQ(b.height, 100);

    EXPECT_TRUE(wingman::Window::resize(win.handle(), 111, 122));
    b = wingman::Window::getBounds(win.handle());
    EXPECT_EQ(b.x, 77);
    EXPECT_EQ(b.y, 88);
    EXPECT_EQ(b.width, 111);
    EXPECT_EQ(b.height, 122);

    EXPECT_TRUE(wingman::Window::setBounds(win.handle(), {11, 22, 101, 103}));
    b = wingman::Window::getBounds(win.handle());
    EXPECT_EQ(b.x, 11);
    EXPECT_EQ(b.y, 22);
    EXPECT_EQ(b.width, 101);
    EXPECT_EQ(b.height, 103);
}

TEST_F(X11PlatformTest, WindowInvalidHandleIsSafe) {
    // Regression guard: an invalid handle used to trigger BadWindow → the Xlib default error handler would
    // exit() and kill the whole process; now it fails gracefully with empty values/false (tolerant handler,
    // same as x11_capture), and writes no longer falsely succeed thanks to the top-level isValid precondition.
    X11ServerLockGuard x11Lock;
    const wingman::WindowHandle dead = 0xDEADBEEF;

    EXPECT_FALSE(wingman::Window::isValid(dead));
    EXPECT_EQ(wingman::Window::getTitle(dead), "");
    const auto emptyBounds = wingman::Window::getBounds(dead);
    EXPECT_EQ(emptyBounds.x, 0);
    EXPECT_EQ(emptyBounds.y, 0);
    EXPECT_EQ(emptyBounds.width, 0);
    EXPECT_EQ(emptyBounds.height, 0);
    EXPECT_FALSE(wingman::Window::isVisible(dead));
    EXPECT_FALSE(wingman::Window::isForeground(dead));
    EXPECT_FALSE(wingman::Window::activate(dead));
    EXPECT_FALSE(wingman::Window::close(dead));
    EXPECT_FALSE(wingman::Window::minimize(dead));
    EXPECT_FALSE(wingman::Window::maximize(dead));
    EXPECT_FALSE(wingman::Window::restore(dead));
    EXPECT_FALSE(wingman::Window::move(dead, 1, 2));
    EXPECT_FALSE(wingman::Window::resize(dead, 3, 4));
    EXPECT_FALSE(wingman::Window::setBounds(dead, {0, 0, 10, 10}));
    EXPECT_FALSE(wingman::Window::waitFor("never-appears-anywhere", 200));
    EXPECT_TRUE(wingman::Window::waitClose("never-appears-anywhere", 200));
}

TEST_F(X11PlatformTest, X11WindowPlatformFeatures) {
    X11ServerLockGuard x11Lock;
    auto window = wingman::platform::linux::createX11Window();
    ASSERT_NE(window, nullptr);
    EXPECT_EQ(window->getBackendName(), "X11");

    TestX11Window win(0, 0, 100, 80, "Wingman Platform Window");
    ASSERT_TRUE(win.valid());

    // WM_CLASS (either res_name or res_class matches). In full runs, earlier cases occasionally cause
    // a lag in X server property synchronization, so findByClassName's enumeration snapshot may briefly
    // miss the new window — poll and wait (up to ~2s)
    auto findByClass = [&window]() {
        return window->findByClassName("wingman-test");
    };
    Window byClass = findByClass();
    for (int i = 0; i < 40 && byClass != win.handle(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        byClass = findByClass();
    }
    EXPECT_EQ(byClass, win.handle());
    EXPECT_EQ(window->findByClassName("WingmanTest"), win.handle());
    // No matching class: returns NullWindowHandle after exhausting the enumeration (existing cases only tested the hit branch)
    EXPECT_EQ(window->findByClassName("definitely-no-such-class"), wingman::platform::NullWindowHandle);

    // _NET_WM_PID
    auto byPid = window->findByProcessId(static_cast<uint32_t>(::getpid()));
    EXPECT_NE(std::find(byPid.begin(), byPid.end(), win.handle()), byPid.end());
    const auto pid = window->getProcessId(win.handle());
    ASSERT_TRUE(pid.has_value());
    EXPECT_EQ(*pid, static_cast<uint32_t>(::getpid()));

    // hide/show flips: XUnmapWindow/XMapWindow take effect directly, no WM needed
    EXPECT_TRUE(window->hide(win.handle()));
    EXPECT_FALSE(window->isVisible(win.handle()));
    EXPECT_TRUE(window->show(win.handle()));
    EXPECT_TRUE(window->isVisible(win.handle()));

    // activate: really runs XRaiseWindow + XSetInputFocus (without a WM,
    // nobody maintains _NET_ACTIVE_WINDOW, so only assert the request itself succeeds)
    EXPECT_TRUE(window->activate(win.handle()));
}

TEST_F(X11PlatformTest, X11WindowCloseCenterAndWaitFamily) {
    // Batch-10 top-ups: the polling/timeout paths of close/forceClose/center and the wait family —
    // existing top-level facade cases only covered waitFor's immediate hit and waitClose's immediate true;
    // the backend waitFor polling loop, waitClose timeout false, waitForForeground, and
    // close/forceClose/center were never reached.
    X11ServerLockGuard x11Lock;
    auto window = wingman::platform::linux::createX11Window();
    ASSERT_NE(window, nullptr);

    // Process-unique title: X server window enumeration is global, so under ctest --parallel
    // same-titled windows from other test processes could cross-interfere with title-matching assertions (waitFor/waitClose)
    const std::string uniqueTitle = std::string("Wingman Close Center Window #") +
        std::to_string(static_cast<long>(::getpid()));
    TestX11Window win(0, 0, 120, 90, uniqueTitle.c_str());
    ASSERT_TRUE(win.valid());
    win.setActive();

    // center: centers against DefaultScreenOfDisplay dimensions (XGetWindowAttributes + XMoveWindow)
    EXPECT_TRUE(window->center(win.handle(), 0));

    // Wait family: a 250ms polling window is enough to cover the sleep loop body
    EXPECT_FALSE(window->waitFor("no-such-title-anywhere", 250));
    EXPECT_FALSE(window->waitClose(uniqueTitle, 250));   // window exists → poll until timeout
    EXPECT_TRUE(window->waitClose("no-such-title-anywhere", 250)); // no match → immediately true
    EXPECT_FALSE(window->waitForForeground(0xDEADBEEF, 250));      // dead handle is not foreground
    EXPECT_TRUE(window->waitForForeground(win.handle(), 2000));    // setActive already wrote _NET_ACTIVE_WINDOW

    const auto info = window->getBackendInfo();
    EXPECT_EQ(info.name, "X11");
    EXPECT_TRUE(info.isInitialized);

    // close: the WM_PROTOCOLS/WM_DELETE_WINDOW ClientMessage is sent successfully (without a WM,
    // nobody responds, so asserting on the request itself is enough)
    EXPECT_TRUE(window->close(win.handle()));

    // forceClose (XKillClient) must target a window owned by "another client": XKillClient
    // terminates the connection owning the resource — win was created by this process's display_, so killing it
    // would cut our own X connection (any later Xlib call triggers a fatal IO error and exits the process).
    // The real scenario force-kills an external process's window, so a forked child plays that role.
    int fds[2];
    ASSERT_EQ(pipe(fds), 0);
    const pid_t holder = fork();
    ASSERT_GE(holder, 0);
    if (holder == 0) {
        // Child: opens its own X connection, creates a window, and passes the handle to the parent via a pipe;
        // after the connection is killed (EOF readable), _exit skips the gcov flush to avoid gcda merge contention with the parent
        close(fds[0]);
        Display* d = openX11Display(nullptr);
        if (!d) _exit(1);
        Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), 10, 10, 80, 60, 0, 0, 0);
        if (w == 0) _exit(3); // if window creation fails, the parent's forceClose(0) is guaranteed to fail
        XMapWindow(d, w);
        // XSync rather than XFlush: before handing the handle to the parent, CreateWindow/MapWindow
        // must be processed by the server. XFlush only guarantees dispatch — the parent could XKillClient
        // before the server creates the window, killing a resource that does not exist yet and leaving the child
        // stuck in select until the parent's 5s guard fires (one of the registered flakes on 2026-09-27)
        XSync(d, False);
        if (::write(fds[1], &w, sizeof(w)) != static_cast<ssize_t>(sizeof(w))) _exit(2);
        close(fds[1]);
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(ConnectionNumber(d), &rfds);
        // Time-limited select: if XKillClient fails to arrive, EOF never comes, and without a timeout
        // the parent's waitpid would hang the whole run (observed once during v18 baseline collection)
        struct timeval tv = {10, 0};
        select(ConnectionNumber(d) + 1, &rfds, nullptr, nullptr, &tv);
        _exit(0);
    }
    close(fds[1]);
    Window foreignWin = 0;
    const ssize_t n = ::read(fds[0], &foreignWin, sizeof(foreignWin));
    close(fds[0]);
    ASSERT_EQ(n, static_cast<ssize_t>(sizeof(foreignWin)));

    EXPECT_TRUE(window->forceClose(foreignWin));
    int holderStatus = 0;
    // Anti-hang guard: normally the connection is killed and select sees EOF immediately; in extreme timing
    // (XKillClient misses), the child stays in select and a blocking waitpid(0) would hang the entire run —
    // so poll with a limit, then SIGKILL and reap on timeout while reporting the failure honestly. The baseline
    // 5s scales with CPU oversubscription: when a shared machine's load is several times its core count, the child
    // can be scheduling-starved from EOF to reaping, and a fixed window reports load rather than the behavior under test
    const double oversell = x11OversubscriptionFactor();
    const int reapIterations = static_cast<int>(100 * oversell);
    bool holderGone = false;
    for (int i = 0; i < reapIterations; ++i) {
        if (waitpid(holder, &holderStatus, WNOHANG) == holder) {
            holderGone = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (!holderGone) {
        kill(holder, SIGKILL);
        waitpid(holder, &holderStatus, 0);
        ADD_FAILURE() << "holder did not exit within " << (reapIterations * 50 / 1000)
                      << "s after forceClose (load factor " << oversell << ")";
    }
    EXPECT_TRUE(WIFEXITED(holderStatus));
    for (int i = 0; i < 20 && window->isValid(foreignWin); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    EXPECT_FALSE(window->isValid(foreignWin));  // killing the connection also destroys all its resources
}

// Regression pin (2026-09-27 flake root-cause round): when a previous local connection has just disconnected
// and a new connection arrives immediately, the X server transiently cuts the new one during accept — confirmed on
// both sides by strace: after reading SO_PEERCRED and /proc/<pid>/cmdline the server shuts down without even reading
// the setup request, XOpenDisplay returns NULL, and an immediate reopen succeeds (a bare open→close loop at load≈40
// failed 11/3000 times, and all 11 retries succeeded). Back then ~1/4 of single-case runs were red under xvfb-run:
// facade initialize hit one rejection → initialized_=false → center/close/isInitialized all false, forceClose
// missed, and the holder guard fired — the whole domino traced back to that one open. Fix = production-side
// openX11Display retry (x11_display.hpp). Each round = a probe connection open→close immediately followed by
// the facade open, reproducing the observed race shape. 25 rounds: under high load each open takes ~75ms, so the
// test runs ~6s; the transient rejection itself is not asserted (bare open failures are the expected stress) — what
// is pinned is that the facade must survive via retry and remain functional in the last round.
TEST_F(X11PlatformTest, WindowInitializeSurvivesConnectionChurn) {
    X11ServerLockGuard x11Lock;
    for (int i = 0; i < 25; ++i) {
        Display* probe = XOpenDisplay(nullptr);
        if (probe) {
            XCloseDisplay(probe);
        }
        auto window = wingman::platform::linux::createX11Window();
        ASSERT_NE(window, nullptr) << "iter " << i;
        EXPECT_TRUE(window->getBackendInfo().isInitialized)
            << "iter " << i << ": facade initialize() succumbed to transient churn";
    }
    // The facade remains functional in the last round (after churn it is not just an empty shell)
    auto window = wingman::platform::linux::createX11Window();
    ASSERT_NE(window, nullptr);
    TestX11Window win(0, 0, 120, 90, "Wingman Churn Window");
    ASSERT_TRUE(win.valid());
    win.setActive();
    EXPECT_TRUE(window->center(win.handle(), 0));
    EXPECT_TRUE(window->close(win.handle()));
}


TEST_F(X11PlatformTest, WindowCenterInvalidHandleReturnsFalse) {
    X11ServerLockGuard x11Lock;
    auto window = wingman::platform::linux::createX11Window();
    ASSERT_NE(window, nullptr);
    // XGetWindowAttributes(dead handle) fails → false (line 290)
    EXPECT_FALSE(window->center(0xDEADBEEF, 0));
}


#endif // __linux__
