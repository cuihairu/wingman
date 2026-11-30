// End-to-end verification of XRecord positive-path recording (Linux-only build,
// same pattern as platform_x11_*_test.cpp).
//
// Complements the state-machine cases in recorder_test.cpp: this file verifies
// the "capture -> save" happy path -- inject real key presses via XTest after
// start, then assert XRecord captured events that can be serialized.
//
// Xvfb (RECORD 1.13) is proven usable: EnableContext succeeds and StartOfData
// arrives within milliseconds. GTEST_SKIP only when no X server is available
// (DISPLAY unavailable).
//
// Injected keys go to the currently focused window: prefer F13 (no side effects
// on most desktops), falling back to the normal key 'a' with a note in the
// output if no keycode mapping exists.

#if defined(__linux__)

#include <gtest/gtest.h>

#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/extensions/XTest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include "x11_test_lock.hpp"
#include "platform/linux/x11_display.hpp"  // openX11Display: retries on transient accept refusal
#include "wingman/recorder.hpp"

namespace fs = std::filesystem;

namespace {

// XTest injects a complete key press (press + release).
// Must use XSync rather than XFlush: XFlush only writes to the socket without
// waiting for server consumption, so FakeInput requests may stall on the
// server side and never get injected (observed: RECORD saw no events within
// 2s on Xvfb); XSync's round-trip forces the server to process the request
// before the event lands.
void injectKeyTap(Display* d, unsigned int keycode) {
    XTestFakeKeyEvent(d, keycode, True, CurrentTime);
    XSync(d, False);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    XTestFakeKeyEvent(d, keycode, False, CurrentTime);
    XSync(d, False);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
}

// Pick the injection key: prefer F13 (no desktop side effects), fall back to 'a' if keycode is 0 (no mapping).
unsigned int pickInjectKeycode(Display* d, bool& usedFallback) {
    unsigned int kc = static_cast<unsigned int>(XKeysymToKeycode(d, XK_F13));
    if (kc != 0) {
        usedFallback = false;
        return kc;
    }
    usedFallback = true;
    return static_cast<unsigned int>(XKeysymToKeycode(d, XK_a));
}

} // namespace

TEST(RecorderX11E2E, RecordsXTestInjectedKeyEvents) {
    // The RECORD context and XTest injection are both global X-server operations,
    // serialized under the same lock as window/clipboard tests to avoid
    // interference under ctest -j.
    X11ServerLockGuard x11Lock;

    wingman::MacroRecorder recorder;
    recorder.start();
    if (!recorder.isRecording()) {
        GTEST_SKIP() << "RECORD extension unavailable (Xvfb/headless) — "
                        "run on a real desktop X server";
    }

    Display* d = wingman::platform::linux::openX11Display(nullptr);
    ASSERT_NE(d, nullptr);

    bool usedFallback = false;
    const unsigned int keycode = pickInjectKeycode(d, usedFallback);
    ASSERT_NE(keycode, 0) << "neither F13 nor 'a' has a keycode mapping";
    // When usedFallback is set, injected 'a' goes to the focused window (acceptable for manual verification on a real desktop).

    constexpr int kTaps = 3;
    for (int i = 0; i < kTaps; ++i) {
        injectKeyTap(d, keycode);
    }

    // Capture happens asynchronously on the recorder's internal thread: poll for up to ~2s.
    bool captured = false;
    for (int i = 0; i < 40; ++i) {
        if (recorder.getEventCount() >= static_cast<size_t>(kTaps)) {
            captured = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    recorder.stop();
    XCloseDisplay(d);

    EXPECT_TRUE(captured) << "XRecord did not capture " << kTaps
                          << " injected key events within 2s (captured="
                          << recorder.getEventCount() << ")";
    EXPECT_GE(recorder.getEventCount(), static_cast<size_t>(kTaps));
}

TEST(RecorderX11E2E, SavesCapturedEventsToJSON) {
    X11ServerLockGuard x11Lock;

    wingman::MacroRecorder recorder;
    recorder.start();
    if (!recorder.isRecording()) {
        GTEST_SKIP() << "RECORD extension unavailable (Xvfb/headless) — "
                        "run on a real desktop X server";
    }

    Display* d = wingman::platform::linux::openX11Display(nullptr);
    ASSERT_NE(d, nullptr);

    bool usedFallback = false;
    const unsigned int keycode = pickInjectKeycode(d, usedFallback);
    ASSERT_NE(keycode, 0);
    injectKeyTap(d, keycode);

    for (int i = 0; i < 40 && recorder.getEventCount() < 1; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    recorder.stop();
    XCloseDisplay(d);

    ASSERT_GE(recorder.getEventCount(), 1u);

    const auto path =
        (fs::temp_directory_path() /
         ("test_recorder_e2e_" +
          std::to_string(
              std::chrono::steady_clock::now().time_since_epoch().count()) +
          ".json"))
            .string();
    EXPECT_TRUE(recorder.saveToJSON(path));

    std::ifstream file(path);
    const std::string content((std::istreambuf_iterator<char>(file)),
                              std::istreambuf_iterator<char>());
    std::error_code ec;
    fs::remove(path, ec);

    EXPECT_NE(content.find("\"events\""), std::string::npos)
        << "saved JSON lacks events array";
    // Only key presses were injected: the x11_recorder callback maps KeyPress to
    // KeyDown (RecordedEventType enum value 5; KeyRelease is discarded), so type should be 5.
    EXPECT_NE(content.find("\"type\": 5"), std::string::npos)
        << "saved JSON lacks a KeyDown event";
    // Match the keyCode field value exactly (a bare number would falsely match inside timestamp).
    EXPECT_NE(content.find("\"keyCode\": " +
                           std::to_string(static_cast<int>(keycode))),
              std::string::npos)
        << "saved JSON lacks the injected keycode " << keycode;
}

#endif // __linux__
