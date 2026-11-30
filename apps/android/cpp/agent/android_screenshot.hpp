#pragma once

// screenshot.capture command handling (A2, NDK-only).
//
// Returns the same JSON shape as the desktop screenshot_handler (JPEG q82 + base64
// data URI), so the Go server workflow's screenshot step (executeScreenshotStep →
// screenshotPayload) consumes it with zero changes.

#include <string>

#include "platform/android/android_host_bridge.hpp"
#include "wingman/agentcore/remote_client.hpp"

namespace wingman::android {

// data: command parameters sent by the server (flattened CommandData, region as a JSON string)
// bridge: host bridge (null/capture not authorized → CommandResult::error)
runtime::CommandResult handleScreenshotCapture(
    const runtime::CommandData& data,
    platform::android::AndroidHostBridge* bridge);

} // namespace wingman::android
