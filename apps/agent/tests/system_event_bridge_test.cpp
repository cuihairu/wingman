// system_event_bridge end-to-end: installSystemEventBridge subscribes to the unified system event source
// (systemwatch.* / filewatcher.* / trigger.fired / trigger.action / macro.state / macro.recorded) ->
// republishes them unchanged into EventBuffer (method names match event names) -> GUI pulls via events.drain.
// Asserts method-name pass-through, payload pass-through, timestamps; repeated install is idempotent (no duplicate
// subscriptions, guarding against a subscription-leak regression).
#include <gtest/gtest.h>

#include "wingman/runtime/notify_bridge.hpp"
#include "wingman/agentcore/event_buffer.hpp"
#include "wingman/event.hpp"

#include <nlohmann/json.hpp>

using nlohmann::json;

namespace {

std::size_t drainAll() {
    return wingman::runtime::EventBuffer::instance().drain(5000).size();
}

const wingman::runtime::IpcEvent* findEvent(const std::vector<wingman::runtime::IpcEvent>& events,
    const std::string& method) {
    for (const auto& e : events) {
        if (e.method == method) return &e;
    }
    return nullptr;
}

} // namespace

TEST(SystemEventBridgeTest, ForwardsSystemEventsToEventBuffer) {
    wingman::runtime::installSystemEventBridge();
    ASSERT_EQ(drainAll(), 0u);

    wingman::EventHub::instance().emit("systemwatch.process", json{{"action", "started"}, {"pid", 42}}, "test");
    wingman::EventHub::instance().emit("filewatcher.changed", json{{"type", "added"}, {"path", "/tmp/x"}}, "test");
    wingman::EventHub::instance().emit("trigger.action", json{{"name", "t1"}, {"actionCount", 2}}, "test");
    wingman::EventHub::instance().emit("macro.state", json{{"state", "playing"}}, "test");

    auto events = wingman::runtime::EventBuffer::instance().drain(100);

    // Methods map one-to-one to event names (no renaming)
    const auto* proc = findEvent(events, "systemwatch.process");
    ASSERT_NE(proc, nullptr) << "systemwatch.process not forwarded";
    EXPECT_EQ(proc->payload.value("pid", 0), 42);

    const auto* fw = findEvent(events, "filewatcher.changed");
    ASSERT_NE(fw, nullptr) << "filewatcher.changed not forwarded";
    EXPECT_EQ(fw->payload.value("path", ""), "/tmp/x");

    const auto* act = findEvent(events, "trigger.action");
    ASSERT_NE(act, nullptr) << "trigger.action not forwarded";
    EXPECT_EQ(act->payload.value("actionCount", 0), 2);

    const auto* macro = findEvent(events, "macro.state");
    ASSERT_NE(macro, nullptr) << "macro.state not forwarded";
    EXPECT_EQ(macro->payload.value("state", ""), "playing");
    EXPECT_GT(macro->timestamp, 0u);
}

TEST(SystemEventBridgeTest, InstallIsIdempotent) {
    wingman::runtime::installSystemEventBridge();
    wingman::runtime::installSystemEventBridge(); // second install must be a no-op
    ASSERT_EQ(drainAll(), 0u);

    wingman::EventHub::instance().emit("macro.recorded", json{{"type", "key_down"}}, "test");

    auto events = wingman::runtime::EventBuffer::instance().drain(100);
    int hits = 0;
    for (const auto& e : events) {
        if (e.method == "macro.recorded") ++hits;
    }
    EXPECT_EQ(hits, 1); // subscription-leak regression: repeated install used to deliver twice
}

// Task/workflow lifecycle and hotkey error events are also forwarded unchanged (auto-bridge rule completed:
// previously only the systemwatch/filewatcher/trigger/macro families were bridged)
TEST(SystemEventBridgeTest, ForwardsTaskAndOrchestrationEvents) {
    wingman::runtime::installSystemEventBridge();
    ASSERT_EQ(drainAll(), 0u);

    wingman::EventHub::instance().emit("task.submitted", json{{"taskId", "t1"}}, "test");
    wingman::EventHub::instance().emit("task.started", json{{"taskId", "t1"}}, "test");
    wingman::EventHub::instance().emit("task.succeeded", json{{"taskId", "t2"}}, "test");
    wingman::EventHub::instance().emit("task.failed", json{{"taskId", "t3"}, {"error", "boom"}}, "test");
    wingman::EventHub::instance().emit("task.timeout", json{{"taskId", "t4"}}, "test");
    wingman::EventHub::instance().emit("task.canceled", json{{"taskId", "t5"}}, "test");
    wingman::EventHub::instance().emit("task.paused", json{{"taskId", "t6"}}, "test");
    wingman::EventHub::instance().emit("task.resumed", json{{"taskId", "t7"}}, "test");
    wingman::EventHub::instance().emit("task.error", json{{"error", "rejected"}}, "test");
    wingman::EventHub::instance().emit("orchestration.started", json{{"workflow", "wf-1"}}, "test");
    wingman::EventHub::instance().emit("orchestration.task_finished",
        json{{"workflow", "wf-1"}, {"task", "a"}, {"status", "succeeded"}}, "test");
    wingman::EventHub::instance().emit("orchestration.finished",
        json{{"workflow", "wf-1"}, {"status", "failed"}, {"tasks", {{"failed", 1}}}}, "test");
    wingman::EventHub::instance().emit("orchestration.error", json{{"error", "bad graph"}}, "test");
    wingman::EventHub::instance().emit("hotkey.error", json{{"error", "not threadsafe"}}, "test");

    auto events = wingman::runtime::EventBuffer::instance().drain(100);

    // All method families pass through (14 types, each checked)
    const char* expected[] = {
        "task.submitted", "task.started", "task.succeeded", "task.failed",
        "task.timeout", "task.canceled", "task.paused", "task.resumed",
        "task.error", "orchestration.started", "orchestration.task_finished",
        "orchestration.finished", "orchestration.error", "hotkey.error",
    };
    for (const char* type : expected) {
        EXPECT_NE(findEvent(events, type), nullptr) << type << " not forwarded";
    }
    EXPECT_EQ(events.size(), sizeof(expected) / sizeof(expected[0]));

    // Payload passes through unchanged
    const auto* failed = findEvent(events, "task.failed");
    ASSERT_NE(failed, nullptr);
    EXPECT_EQ(failed->payload.value("error", ""), "boom");
    const auto* done = findEvent(events, "orchestration.finished");
    ASSERT_NE(done, nullptr);
    EXPECT_EQ(done->payload.value("tasks", json::object()).value("failed", 0), 1);
    EXPECT_GT(done->timestamp, 0u);
}
