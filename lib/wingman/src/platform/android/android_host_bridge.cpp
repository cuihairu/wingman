#include "platform/android/android_host_bridge.hpp"

#include <atomic>

namespace wingman::platform::android {

namespace {
// Same pattern as macro_module's global recorder: observation via a bare atomic pointer; ownership stays with the injector
std::atomic<AndroidHostBridge*> g_bridge{nullptr};
} // namespace

void setGlobalHostBridge(AndroidHostBridge* bridge) {
    g_bridge.store(bridge, std::memory_order_release);
}

AndroidHostBridge* globalHostBridge() {
    return g_bridge.load(std::memory_order_acquire);
}

} // namespace wingman::platform::android
