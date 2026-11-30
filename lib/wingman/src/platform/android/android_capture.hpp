#pragma once

// Android MediaProjection capture source (A2, docs/android-agent-design.md §5.6).
//
// Wraps AndroidHostBridge's captureFrame as a generic ICaptureSource,
// consumed by the wingman.screen / wingman.vision script APIs and the
// screenshot.capture command (ImageAnalyzer takes the Bitmap this source
// produces directly).
// When screen casting is not authorized or the host bridge is absent,
// isAvailable()=false and capture() returns nullptr.

#include "platform/android/android_host_bridge.hpp"
#include "wingman/capture/capture_source.hpp"

namespace wingman::platform::android {

class AndroidCaptureSource : public capture::ICaptureSource {
public:
    // When bridge is null (defaults to globalHostBridge()), each capability
    // degrades to unavailable
    explicit AndroidCaptureSource(AndroidHostBridge* bridge = nullptr);

    std::unique_ptr<Bitmap> capture(const Rect& region = {}) override;
    Rect getBounds() const override;
    bool isAvailable() const override;
    std::string getName() const override;

private:
    AndroidHostBridge* resolveBridge() const;

    AndroidHostBridge* bridge_;  // null = fetch the global bridge on every call
};

} // namespace wingman::platform::android
