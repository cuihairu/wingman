// Android assembly for Screen::capture (built only in NDK builds, gated by
// the androidagent CMake if(ANDROID) condition). The common-layer screen.cpp
// platform sections carry no __ANDROID__ segment (boundary guard frozen, no
// new ones), yet the AI provider (vision_ai.cpp) default frame-capture path
// references the Screen::capture symbol — the NDK link surface is provided by
// this tenant TU reverse-including the common header (§5.5 tenant direction:
// platform/* may depend on wingman common headers, never the reverse).
// registerAndroidApis normally injects a captureFrame provider; this assembly
// is the fallback path when none was injected (returns nullptr when the
// global bridge is missing, following provider failure semantics).

#include "wingman/screen.hpp"

#include "platform/android/android_capture.hpp"

namespace wingman {

std::unique_ptr<Bitmap> Screen::capture() {
    platform::android::AndroidCaptureSource source;
    return source.capture(Rect());  // empty region = full frame
}

std::unique_ptr<Bitmap> Screen::capture(const Rect& region) {
    platform::android::AndroidCaptureSource source;
    return source.capture(region);
}

} // namespace wingman
