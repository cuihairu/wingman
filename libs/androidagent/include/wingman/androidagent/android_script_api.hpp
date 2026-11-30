#pragma once

// Android scripting capability API (A2, docs/android-agent-design.md §5.6).
//
// Wraps the host bridge (gesture injection + MediaProjection capture) into the
// wingman.input / wingman.screen / wingman.vision Lua APIs with the same names
// and shapes as on the desktop:
//   - Color and image search go through lib/wingman's ImageAnalyzer
//     (bitmap-first: one frame per analysis, no repeated screenshot for each
//     lookup — a structural difference from desktop Vision, which re-captures
//     on every call; see the design doc);
//   - with a null bridge (accessibility/casting not authorized, or host not
//     registered) functions degrade to false/nil instead of throwing
//     (defensive: scripts can fall back based on the returned values).
//
// Pure C++: depends only on sol2 + the AndroidHostBridge abstraction +
// ImageAnalyzer; no JNI (translation lives in jni_bridge.cpp). Desktop
// lua_tests exercise it directly with a fake bridge.

#include <atomic>
#include <string>

#include <sol/sol.hpp>

#include "platform/android/android_host_bridge.hpp"

namespace wingman::android {

// Mounts the input/screen/vision sub-tables under lua["wingman"].
// stopFlag is used to interrupt input.delay's sliced sleeps; bridge may be null.
void registerAndroidApis(sol::state& lua, std::atomic<bool>& stopFlag,
                         platform::android::AndroidHostBridge* bridge,
                         const std::string& filesDir);

} // namespace wingman::android
