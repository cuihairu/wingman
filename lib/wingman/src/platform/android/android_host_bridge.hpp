#pragma once

// Android host bridge (A2, docs/android-agent-design.md §5.6 reverse JNI bridge).
//
// lib/wingman depends on no JNI/Android headers: the C++ core (ScriptRunner's
// wingman.input/screen/vision API and the screenshot.capture command) targets
// only this abstraction. The implementation is provided by
// apps/android/cpp/jni_bridge.cpp (the project's single JNIEnv translation
// layer), injected via setGlobalHostBridge before native startup
// (global-setter pattern, same precedent as setGlobalRecorder in
// script/modules).
//
// Contract: every method blocks synchronously until completion/failure/timeout
// and may be called from any thread (the implementer handles JNI attach); when
// a host capability is unavailable (accessibility not granted / screen capture
// not granted) it returns false/an empty frame so callers can degrade — no
// exceptions thrown.

#include "wingman/screen.hpp"

#include <memory>

namespace wingman::platform::android {

class AndroidHostBridge {
public:
    virtual ~AndroidHostBridge() = default;

    // Gesture injection (AccessibilityService#dispatchGesture, runs on the main thread)
    virtual bool tap(int x, int y, int durationMs) = 0;
    virtual bool swipe(int x1, int y1, int x2, int y2, int durationMs) = 0;
    virtual bool longPress(int x, int y, int durationMs) = 0;

    // Screen capture (latest MediaProjection frame, BGRA pixel order, matching
    // the Bitmap layout); returns nullptr when no new frame or not granted
    virtual std::unique_ptr<Bitmap> captureFrame() = 0;

    // Virtual display size (physical pixels); zeroes w/h and returns false when unavailable
    virtual bool screenSize(int& width, int& height) = 0;
};

// Global bridge registration (jni_bridge injects before core startup; null = clear).
// Raw pointer: ownership stays with jni_bridge (GlobalRef lifetime); this side only observes.
void setGlobalHostBridge(AndroidHostBridge* bridge);
AndroidHostBridge* globalHostBridge();

} // namespace wingman::platform::android
