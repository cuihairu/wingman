#if defined(__linux__)

#include "platform_x11_test_common.hpp"

// ========== Monitor metadata (via the createPlatformScreen dispatch chain) ==========

TEST_F(X11PlatformTest, ScreenMetadataViaPlatformFactory) {
    auto screen = wingman::platform::createPlatformScreen();
    ASSERT_NE(screen, nullptr);
    EXPECT_EQ(screen->getBackendName(), "X11");
    EXPECT_GE(screen->getMonitorCount(), 1);

    const auto bounds = screen->getMonitorBounds(0);
    EXPECT_GT(bounds.width, 0);
    EXPECT_GT(bounds.height, 0);
    EXPECT_FALSE(screen->getMonitorName(0).empty());
}

// ========== Capture (X11Capture: XGetImage really reads back the Xvfb framebuffer) ==========

TEST_F(X11PlatformTest, CaptureScreenMatchesMonitorBounds) {
    auto capture = wingman::platform::linux::createX11Capture({});
    ASSERT_NE(capture, nullptr);
    ASSERT_TRUE(capture->isAvailable());
    ASSERT_GE(capture->getMonitorCount(), 1);

    const auto bounds = capture->getMonitorBounds(0);
    auto full = capture->captureScreen(0);
    ASSERT_NE(full, nullptr);
    EXPECT_EQ(full->getWidth(), bounds.width);
    EXPECT_EQ(full->getHeight(), bounds.height);
}

TEST_F(X11PlatformTest, CaptureRegionReturnsRequestedSize) {
    auto capture = wingman::platform::linux::createX11Capture({});
    ASSERT_NE(capture, nullptr);
    ASSERT_TRUE(capture->isAvailable());

    const wingman::platform::Rect region{0, 0, 64, 64};
    auto bitmap = capture->captureRegion(region);
    ASSERT_NE(bitmap, nullptr);
    EXPECT_EQ(bitmap->getWidth(), 64);
    EXPECT_EQ(bitmap->getHeight(), 64);
}

// ========== Top-level Screen assembly (regression guard for the Linux stub that always returned nullptr) ==========

TEST_F(X11PlatformTest, ScreenCaptureRegionReturnsBitmap) {
    auto bitmap = wingman::Screen::capture(wingman::Rect{0, 0, 64, 32});
    ASSERT_NE(bitmap, nullptr);
    EXPECT_EQ(bitmap->getWidth(), 64);
    EXPECT_EQ(bitmap->getHeight(), 32);
}

TEST_F(X11PlatformTest, ScreenCaptureFullScreenMatchesDimensions) {
    auto full = wingman::Screen::capture();
    ASSERT_NE(full, nullptr);
    EXPECT_EQ(full->getWidth(), wingman::Screen::getScreenWidth());
    EXPECT_EQ(full->getHeight(), wingman::Screen::getScreenHeight());
}

TEST_F(X11PlatformTest, ScreenGetPixelOutOfBoundsIsSafe) {
    // Out-of-bounds coordinates used to trigger the default XGetImage BadMatch error handler and exit the process;
    // a tolerant handler now presents the Color() default (Xvfb root is black → out-of-bounds returns black)
    const auto pixel = wingman::Screen::getPixel(-5, -5);
    EXPECT_EQ(pixel.r, 0);
    EXPECT_EQ(pixel.g, 0);
    EXPECT_EQ(pixel.b, 0);
}

TEST_F(X11PlatformTest, ScreenFindColorOnRootWindow) {
    // Self-consistent assertion: first capture and compute the first hit in scan order, then compare exactly
    // against findColor (does not assume the root background is uniform; deterministic on Xvfb and desktop)
    const wingman::Rect region{0, 0, 32, 32};
    auto bitmap = wingman::Screen::capture(region);
    ASSERT_NE(bitmap, nullptr);

    const auto base = bitmap->getPixel(2, 3);
    wingman::Point expected{-1, -1};
    for (int y = 0; y < bitmap->getHeight() && expected.x < 0; ++y) {
        for (int x = 0; x < bitmap->getWidth(); ++x) {
            if (bitmap->getPixel(x, y).matches(base, 0)) {
                expected.x = x;
                expected.y = y;
                break;
            }
        }
    }
    ASSERT_GE(expected.x, 0) << "base color not found in captured region?!";

    wingman::Point result;
    EXPECT_TRUE(wingman::Screen::findColor(base, region, 0, result));
    EXPECT_EQ(result.x, expected.x);
    EXPECT_EQ(result.y, expected.y);

    // With tolerance 10, only assert a miss when the inverted color is more than 10 away from every pixel in the region (holds for a uniform background)
    const auto inverted = wingman::Color(
        static_cast<uint8_t>(~base.r), static_cast<uint8_t>(~base.g),
        static_cast<uint8_t>(~base.b));
    const int dr = static_cast<int>(inverted.r) - static_cast<int>(base.r);
    const int dg = static_cast<int>(inverted.g) - static_cast<int>(base.g);
    const int db = static_cast<int>(inverted.b) - static_cast<int>(base.b);
    if (dr * dr + dg * dg + db * db > 10 * 10) {
        EXPECT_FALSE(wingman::Screen::findColor(inverted, region, 10, result));
    }

    auto many = wingman::Screen::findColors(base, wingman::Rect{0, 0, 8, 4}, 0, 5);
    EXPECT_GE(many.size(), 1u);
    EXPECT_LE(many.size(), 5u);
}

#ifdef WINGMAN_ENABLE_VISION
TEST_F(X11PlatformTest, ScreenFindImageLocatesDrawnPattern) {
    // Template matching (wired in vision builds, shared with Windows): draw an asymmetric pattern on the root window
    // → capture that region to a PNG template → findImage finds it across the full screen. A unique pattern makes the
    // hit location deterministic (multiple perfect matches on a uniform background leave minMaxLoc's location undefined);
    // negative assertion: a nonexistent template path fails gracefully
    X11ServerLockGuard x11Lock;
    Display* d = openX11Display(nullptr);
    ASSERT_NE(d, nullptr);
    Window root = DefaultRootWindow(d);
    GC gc = XCreateGC(d, root, 0, nullptr);
    // Red block + adjacent green block (asymmetric widths) — a unique pattern on the black root window
    XSetForeground(d, gc, 0xFF0000);
    XFillRectangle(d, root, gc, 200, 150, 32, 24);
    XSetForeground(d, gc, 0x00FF00);
    XFillRectangle(d, root, gc, 232, 150, 16, 24);
    XFlush(d);
    XFreeGC(d, gc);
    XCloseDisplay(d);

    const wingman::Rect tplRect{200, 150, 48, 24};
    auto tpl = wingman::Screen::capture(tplRect);
    ASSERT_NE(tpl, nullptr);
    // Self-consistency precondition: capture matches what was drawn (pixels inside red/green blocks hit the corresponding channel)
    EXPECT_EQ(tpl->getPixel(4, 4).r, 255);
    EXPECT_EQ(tpl->getPixel(40, 12).g, 255);

    char path[64];
    std::snprintf(path, sizeof(path), "/tmp/wingman_test_tpl_%d.png",
                  static_cast<int>(::getpid()));
    ASSERT_TRUE(tpl->save(path));

    wingman::Point hit{-1, -1};
    const wingman::Rect full{0, 0, wingman::Screen::getScreenWidth(),
                             wingman::Screen::getScreenHeight()};
    EXPECT_TRUE(wingman::Screen::findImage(path, full, 0.99, hit));
    EXPECT_EQ(hit.x, tplRect.x);
    EXPECT_EQ(hit.y, tplRect.y);

    // Nonexistent template path (imread fails) → graceful false
    EXPECT_FALSE(wingman::Screen::findImage(
        "/nonexistent/wingman-template.png", wingman::Rect{0, 0, 64, 64}, 0.9, hit));
    std::remove(path);

    // Clear the pattern drawn on the root window (self-consistency across runs/other cases)
    d = openX11Display(nullptr);
    if (d) {
        XClearArea(d, DefaultRootWindow(d), tplRect.x, tplRect.y,
                   tplRect.width, tplRect.height, False);
        XFlush(d);
        XCloseDisplay(d);
    }
}
#endif // WINGMAN_ENABLE_VISION


// ========== Full X11Screen method sweep (X11/XRandR implementation of IScreen) ==========
// X11Screen is defined internally in x11_screen.cpp (no header), and the factory calls
// initialize immediately after new — the !initialized_ branch is unreachable from tests, so not forced.

TEST_F(X11PlatformTest, ScreenMonitorInfoFullSweep) {
    auto screen = wingman::platform::createPlatformScreen();
    ASSERT_NE(screen, nullptr);

    const int count = screen->getMonitorCount();
    EXPECT_GE(count, 1);
    const int primary = screen->getPrimaryMonitorIndex();
    EXPECT_GE(primary, 0);
    EXPECT_LT(primary, count);

    const auto bounds = screen->getPrimaryMonitorBounds();
    EXPECT_GT(bounds.width, 0);
    EXPECT_GT(bounds.height, 0);
    // An out-of-range index takes the DefaultScreenOfDisplay fallback and still returns valid dimensions
    const auto fallback = screen->getMonitorBounds(count + 3);
    EXPECT_GT(fallback.width, 0);

    const auto workArea = screen->getMonitorWorkArea(0);
    EXPECT_GT(workArea.width, 0);
    EXPECT_FALSE(screen->getMonitorName(count + 3).empty());
    EXPECT_TRUE(screen->isPrimaryMonitor(primary));
    // Xvfb has a single screen: only the primary exists, non-primary indexes are always false
    if (count > 1) {
        const int other = (primary + 1) % count;
        EXPECT_EQ(screen->isPrimaryMonitor(other), other == primary);
    }
}

TEST_F(X11PlatformTest, ScreenDpiAndCoordinateMapping) {
    auto screen = wingman::platform::createPlatformScreen();
    ASSERT_NE(screen, nullptr);

    const int dpi = screen->getDpi(0);
    EXPECT_GE(dpi, 48);
    EXPECT_LE(dpi, 960);
    const double scale = screen->getDpiScale(0);
    EXPECT_GT(scale, 0.0);

    // Logical↔physical mapping round-trip: allow ±1 rounding error (Xvfb's DPI is derived
    // from screen dimensions/mm, so scale is often not exactly 1.0 and two truncating divisions can differ by 1 pixel)
    const wingman::platform::Point p{123, 45};
    const auto phys = screen->logicalToPhysical(p, 0);
    const auto back = screen->physicalToLogical(phys, 0);
    EXPECT_LE(std::abs(back.x - p.x), 1);
    EXPECT_LE(std::abs(back.y - p.y), 1);
}

TEST_F(X11PlatformTest, ScreenDisplayModesAndVirtualBounds) {
    auto screen = wingman::platform::createPlatformScreen();
    ASSERT_NE(screen, nullptr);

    // Xvfb provides screen resources: the mode list is enumerable (virtual modes have dotClock=0 →
    // the refresh rate is guarded against division by zero to 0, not a garbage value from NaN conversion)
    auto modes = screen->getSupportedDisplayModes(0);
    for (const auto& m : modes) {
        EXPECT_GT(m.width, 0);
        EXPECT_GT(m.height, 0);
        EXPECT_GE(m.refreshRate, 0);
    }
    // Out-of-range index → empty-list branch
    EXPECT_TRUE(screen->getSupportedDisplayModes(9).empty());

    auto current = screen->getCurrentDisplayMode(0);
    ASSERT_TRUE(current.has_value());
    EXPECT_GT(current->width, 0);

    // xrandr mode switching requires root: the implementation always returns false
    EXPECT_FALSE(screen->setDisplayMode(0, {1280, 800, 60, 32}));
    EXPECT_FALSE(screen->resetDisplayMode(0));

    // Screen saver / monitor power: the X11 implementation always reports "inactive"
    EXPECT_FALSE(screen->isScreenSaverRunning());
    EXPECT_FALSE(screen->isMonitorOff());
    screen->startScreenSaver();
    screen->wakeUpMonitor();

    const auto virt = screen->getVirtualScreenBounds();
    EXPECT_GT(virt.width, 0);
    EXPECT_GT(virt.height, 0);
}

TEST_F(X11PlatformTest, ScreenMonitorFromPointAndWindow) {
    auto screen = wingman::platform::createPlatformScreen();
    ASSERT_NE(screen, nullptr);

    // The origin must be on some monitor (Xvfb single screen → 0)
    EXPECT_EQ(screen->getMonitorFromPoint({0, 0}), 0);

    // TestX11Window's class is WingmanTest/wingman-test, stable and findable
    TestX11Window win(0, 0, 100, 80, "Wingman Screen Monitor Window");
    ASSERT_TRUE(win.valid());
    EXPECT_EQ(screen->getMonitorFromWindow(win.handle()), 0);
    EXPECT_EQ(screen->getMonitorFromWindow(0), 0); // invalid-handle branch

    const auto info = screen->getBackendInfo();
    EXPECT_EQ(info.name, "X11");
    EXPECT_TRUE(info.isInitialized);
}


// ========== Window capture (X11Capture::captureWindow / captureWindowRegion) ==========

TEST_F(X11PlatformTest, CaptureWindowGrabsWindowContent) {
    TestX11Window win(40, 50, 180, 120, "Wingman Capture Window");
    ASSERT_TRUE(win.valid());
    auto capture = wingman::platform::linux::createX11Capture({});
    ASSERT_NE(capture, nullptr);

    // Draw a white block as a content fingerprint (XCreateSimpleWindow's background is 0 → black)
    Display* d = openX11Display(nullptr);
    ASSERT_NE(d, nullptr);
    GC gc = XCreateGC(d, win.handle(), 0, nullptr);
    XSetForeground(d, gc, 0xFFFFFF);
    XFillRectangle(d, win.handle(), gc, 5, 5, 24, 16);
    XFlush(d);
    XFreeGC(d, gc);
    XCloseDisplay(d);

    auto bmp = capture->captureWindow(win.handle());
    ASSERT_NE(bmp, nullptr);
    EXPECT_EQ(bmp->getWidth(), 180);
    EXPECT_EQ(bmp->getHeight(), 120);
    EXPECT_EQ(bmp->getPixel(5, 5).r, 255);    // the white block is really captured
    EXPECT_EQ(bmp->getPixel(5, 5).g, 255);
    EXPECT_EQ(bmp->getPixel(100, 100).r, 0);  // undrawn area keeps the black background
}

TEST_F(X11PlatformTest, CaptureWindowInvalidHandlesAreSafe) {
    auto capture = wingman::platform::linux::createX11Capture({});
    ASSERT_NE(capture, nullptr);

    // An invalid handle is rejected directly
    EXPECT_EQ(capture->captureWindow(0), nullptr);
    EXPECT_EQ(capture->captureWindowRegion(0, wingman::platform::Rect{0, 0, 8, 8}), nullptr);

    // Destroyed handle: XGetWindowAttributes fails → nullptr (tolerant error handler swallows BadWindow)
    Display* d = openX11Display(nullptr);
    ASSERT_NE(d, nullptr);
    Window doomed = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 8, 8, 0, 0, 0);
    XMapWindow(d, doomed);
    XSync(d, False);
    XDestroyWindow(d, doomed);
    XSync(d, False);
    XCloseDisplay(d);
    EXPECT_EQ(capture->captureWindow(doomed), nullptr);
}

TEST_F(X11PlatformTest, CaptureWindowRegionOfWindow) {
    TestX11Window win(0, 0, 160, 100, "Wingman Window Region");
    ASSERT_TRUE(win.valid());
    auto capture = wingman::platform::linux::createX11Capture({});
    ASSERT_NE(capture, nullptr);

    auto bmp = capture->captureWindowRegion(win.handle(), wingman::platform::Rect{0, 0, 64, 48});
    ASSERT_NE(bmp, nullptr);
    EXPECT_EQ(bmp->getWidth(), 64);
    EXPECT_EQ(bmp->getHeight(), 48);

    // An out-of-range region inside the window: XGetImage BadMatch → nullptr (the XGetImage failure branch)
    EXPECT_EQ(capture->captureWindowRegion(win.handle(), wingman::platform::Rect{0, 0, 4096, 4096}),
              nullptr);
}

TEST_F(X11PlatformTest, CaptureMonitorMetadataAndRegionFallback) {
    auto capture = wingman::platform::linux::createX11Capture({});
    ASSERT_NE(capture, nullptr);

    const int count = capture->getMonitorCount();
    EXPECT_GE(count, 1);
    const auto bounds0 = capture->getMonitorBounds(0);
    EXPECT_GT(bounds0.width, 0);
    EXPECT_GT(bounds0.height, 0);
    EXPECT_FALSE(capture->getMonitorName(0).empty());

    // Out-of-range index falls back to full screen / placeholder name (isomorphic with X11Screen)
    const auto fallback = capture->getMonitorBounds(count + 3);
    EXPECT_GT(fallback.width, 0);
    EXPECT_EQ(capture->getMonitorName(count + 3), "Monitor " + std::to_string(count + 3));

    // captureRegion(monitorIndex, region): an explicit region uses the requested size
    auto bmp = capture->captureRegion(0, wingman::platform::Rect{4, 4, 32, 24});
    ASSERT_NE(bmp, nullptr);
    EXPECT_EQ(bmp->getWidth(), 32);
    EXPECT_EQ(bmp->getHeight(), 24);

    // An empty region falls back to the monitor's full bounds
    auto full = capture->captureRegion(0, wingman::platform::Rect{});
    ASSERT_NE(full, nullptr);
    EXPECT_EQ(full->getWidth(), bounds0.width);

    EXPECT_TRUE(capture->isAvailable());
    EXPECT_EQ(capture->getBackendName(), "X11");
    const auto info = capture->getBackendInfo();
    EXPECT_EQ(info.name, "X11");
    EXPECT_TRUE(info.isInitialized);
}


// ========== Batch-11 top-ups: query fallbacks / RESOURCE_MANAGER DPI chain / no-display degradation ==========
//
// XResourceManagerString returns the string cached when the Xlib connection was established, so after
// writing a property a new Display connection (a new createPlatformScreen) is needed to observe it.

namespace {

// RAII for the RESOURCE_MANAGER property: saves the original value in the ctor and restores it in the dtor;
// the guard owns the display and closes it after the restore (the restore must happen while the connection is alive)
class ResourceMgrGuard {
public:
    explicit ResourceMgrGuard(Display* d) : d_(d) {
        root_ = DefaultRootWindow(d_);
        prop_ = XInternAtom(d_, "RESOURCE_MANAGER", False);
        unsigned char* data = nullptr;
        if (XGetWindowProperty(d_, root_, prop_, 0, 8192, False, AnyPropertyType,
                               &type_, &format_, &n_, &after_, &data) == Success && data) {
            orig_.assign(data, data + n_);
            XFree(data);
        }
    }
    ~ResourceMgrGuard() {
        if (!orig_.empty()) {
            XChangeProperty(d_, root_, prop_, type_, format_, PropModeReplace,
                            orig_.data(), static_cast<int>(orig_.size()));
        } else {
            XDeleteProperty(d_, root_, prop_);
        }
        XSync(d_, False);
        XCloseDisplay(d_);
    }

    ResourceMgrGuard(const ResourceMgrGuard&) = delete;
    ResourceMgrGuard& operator=(const ResourceMgrGuard&) = delete;

    void set(const char* text) {
        XChangeProperty(d_, root_, prop_, XA_STRING, 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(text),
                        static_cast<int>(std::strlen(text)));
        XSync(d_, False);
    }

private:
    Display* d_;
    Window root_ = 0;
    Atom prop_ = 0;
    Atom type_ = 0;
    int format_ = 0;
    unsigned long n_ = 0;
    unsigned long after_ = 0;
    std::vector<unsigned char> orig_;
};

// RAII for a broken DISPLAY: points at a display outside the probe range (20..90) that cannot exist on this machine
class BrokenDisplayGuard {
public:
    BrokenDisplayGuard() {
        if (const char* old = ::getenv("DISPLAY")) old_ = old;
        ::setenv("DISPLAY", ":91", 1);
    }
    ~BrokenDisplayGuard() {
        if (old_) {
            ::setenv("DISPLAY", old_->c_str(), 1);
        } else {
            ::unsetenv("DISPLAY");
        }
    }

    BrokenDisplayGuard(const BrokenDisplayGuard&) = delete;
    BrokenDisplayGuard& operator=(const BrokenDisplayGuard&) = delete;

private:
    std::optional<std::string> old_;
};

} // namespace

TEST_F(X11PlatformTest, ScreenMonitorQueryFallbacks) {
    auto screen = wingman::platform::createPlatformScreen();
    ASSERT_NE(screen, nullptr);

    // Out-of-bounds coordinates land on no monitor → XRRGetMonitors exhausts the list and returns 0 (lines 237-238)
    EXPECT_EQ(screen->getMonitorFromPoint({999999, 999999}), 0);
    // Nonzero dead handle → XGetWindowAttributes fails → 0 (line 246; hwnd==0 was already covered by
    // ScreenMonitorFromPointAndWindow, this is the other branch of the same line)
    EXPECT_EQ(screen->getMonitorFromWindow(0xDEADBEEF), 0);
}

TEST_F(X11PlatformTest, ScreenDpiResourceManagerChain) {
    X11ServerLockGuard x11Lock;
    Display* d = openX11Display(nullptr);
    ASSERT_NE(d, nullptr);
    ResourceMgrGuard guard(d);

    // Variant 1: the Xft.dpi resource hits → atoi returns directly (lines 114-121)
    guard.set("Xft.dpi: 112\n");
    {
        auto screen = wingman::platform::createPlatformScreen();
        ASSERT_NE(screen, nullptr);
        EXPECT_EQ(screen->getDpi(0), 112);
    }

    // Variant 2: the resource DB parses but has no Xft.dpi → GetResource fails; after destroying the db,
    // fall back to the screen physical-dimension conversion (lines 123-130)
    guard.set("custom.key: value\n");
    {
        auto screen = wingman::platform::createPlatformScreen();
        ASSERT_NE(screen, nullptr);
        const int dpi = screen->getDpi(0);
        EXPECT_GT(dpi, 0);
        EXPECT_LE(dpi, 960);
    }
}

TEST_F(X11PlatformTest, ScreenStaticApiFailsGracefullyWithoutDisplay) {
    // Broken DISPLAY: all capture/query failure branches of the static facade fail gracefully
    // (screen.cpp 854/867-869/878-880/887-889/896-898/917-919 +
    // x11_screen initialize failure 20-21)
    BrokenDisplayGuard broken;

    auto screen = wingman::platform::createPlatformScreen();
    ASSERT_NE(screen, nullptr);
    EXPECT_FALSE(screen->getBackendInfo().isInitialized);

    EXPECT_EQ(wingman::Screen::capture(), nullptr);
    EXPECT_EQ(wingman::Screen::capture(wingman::Rect{1, 1, 5, 5}), nullptr);
    const auto px = wingman::Screen::getPixel(3, 4);
    EXPECT_EQ(px.r, 0);
    EXPECT_EQ(px.g, 0);
    EXPECT_EQ(px.b, 0);
    wingman::Point pt;
    EXPECT_FALSE(wingman::Screen::findColor(
        wingman::Color(1, 2, 3), wingman::Rect{0, 0, 8, 8}, 0, pt));
    EXPECT_TRUE(wingman::Screen::findColors(
        wingman::Color(1, 2, 3), wingman::Rect{0, 0, 8, 8}, 0).empty());
}

TEST_F(X11PlatformTest, ScreenCaptureEmptyRegionRejectedEarly) {
    // An empty region is rejected before a capture connection is created (lines 874-876, independent of X availability)
    EXPECT_EQ(wingman::Screen::capture(wingman::Rect{0, 0, 0, 0}), nullptr);
    EXPECT_EQ(wingman::Screen::capture(wingman::Rect{5, 5, -1, 10}), nullptr);
}


#endif // __linux__
