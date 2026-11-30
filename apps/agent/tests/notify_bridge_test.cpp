// notify_bridge end-to-end: installNotifyBridge subscribes to notify.tray.* intent events ->
// republishes them into EventBuffer (method with the "notify." prefix stripped) -> GUI pulls via events.drain.
// Asserts forwarding names, payload pass-through, timestamps; repeated install is idempotent (no duplicate
// subscriptions, guarding against a leak that forwards the same intent N times).
#include <gtest/gtest.h>

#include "wingman/runtime/notify_bridge.hpp"
#include "wingman/agentcore/event_buffer.hpp"
#include "wingman/event.hpp"

#include <nlohmann/json.hpp>

using nlohmann::json;

namespace {

/// Cleanup: drain pre-existing events from the buffer (left by other tests or glue code),
/// returning the count for diagnostics.
std::size_t drainAll() {
    return wingman::runtime::EventBuffer::instance().drain(5000).size();
}

/// Find an event with the given method in the buffer (nullptr if not found)
const wingman::runtime::IpcEvent* findEvent(const std::vector<wingman::runtime::IpcEvent>& events,
    const std::string& method) {
    for (const auto& e : events) {
        if (e.method == method) return &e;
    }
    return nullptr;
}

} // namespace

TEST(NotifyBridgeTest, ForwardsIntentEventsToEventBuffer) {
    wingman::runtime::installNotifyBridge();
    ASSERT_EQ(drainAll(), 0u);

    wingman::EventHub::instance().emit("notify.tray.show", json{{"ts", 1}}, "test");
    wingman::EventHub::instance().emit("notify.tray.badge", json{{"text", "3"}}, "test");

    auto events = wingman::runtime::EventBuffer::instance().drain(100);

    const auto* show = findEvent(events, "tray.show");
    ASSERT_NE(show, nullptr) << "notify.tray.show not forwarded to EventBuffer";
    EXPECT_EQ(show->payload.value("ts", 0), 1);

    const auto* badge = findEvent(events, "tray.badge");
    ASSERT_NE(badge, nullptr) << "notify.tray.badge not forwarded to EventBuffer";
    EXPECT_EQ(badge->payload.value("text", ""), "3");
    EXPECT_GT(badge->timestamp, 0u);
}

TEST(NotifyBridgeTest, InstallIsIdempotent) {
    wingman::runtime::installNotifyBridge();
    wingman::runtime::installNotifyBridge(); // second install must be a no-op
    ASSERT_EQ(drainAll(), 0u);

    wingman::EventHub::instance().emit("notify.tray.tooltip", json{{"text", "hi"}}, "test");

    auto events = wingman::runtime::EventBuffer::instance().drain(100);
    int hits = 0;
    for (const auto& e : events) {
        if (e.method == "tray.tooltip") ++hits;
    }
    // Subscription-leak regression: repeated install used to deliver the same intent twice
    EXPECT_EQ(hits, 1);
}
