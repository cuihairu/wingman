// EventHub defensive-branch coverage tests (batch 11, previously zero coverage):
// empty type subscribe/emit rejection (event.cpp 18-19/97), overlong type
// (23-25/102-104), overlong subscriber name (29-31), per-event subscription cap
// (39-41), once-subscription auto-removal after a successful emit, and handler
// exception swallowing (136-144).
// All are pure in-memory logic branches with no platform dependency.
// Note: the four misses at lines 23/29/39/102 are line-attribution artifacts of
// the first line of multi-line spdlog::warn calls (GCC attributes all call
// instructions to the continuation line); the branches themselves are covered —
// condition/continuation/return line counts are all present.
#include <gtest/gtest.h>
#include <stdexcept>
#include <string>
#include <vector>

#include "wingman/event.hpp"

using wingman::EventHub;
using wingman::EventMessage;

namespace {

constexpr size_t kMaxType = wingman::MAX_EVENT_TYPE_LENGTH;   // 256
constexpr size_t kMaxName = wingman::MAX_EVENT_NAME_LENGTH;   // 128

} // anonymous namespace

TEST(EventHubGuardTest, SubscribeRejectsEmptyType) {
    EventHub& hub = EventHub::instance();
    EXPECT_EQ(hub.subscribe("", [](const EventMessage&) {}, "batch11-empty-type"), 0u);
}

TEST(EventHubGuardTest, SubscribeRejectsOverlongType) {
    EventHub& hub = EventHub::instance();
    const std::string tooLong(kMaxType + 1, 't');
    EXPECT_EQ(hub.subscribe(tooLong, [](const EventMessage&) {}), 0u);
    // Boundary length (=256) should be accepted, then cleaned up
    const std::string atLimit(kMaxType, 't');
    const uint64_t id = hub.subscribe(atLimit, [](const EventMessage&) {}, "batch11-limit-type");
    EXPECT_NE(id, 0u);
    hub.unsubscribe(id);
}

TEST(EventHubGuardTest, SubscribeRejectsOverlongName) {
    EventHub& hub = EventHub::instance();
    const std::string tooLongName(kMaxName + 1, 'n');
    EXPECT_EQ(hub.subscribe("batch11.long.name", [](const EventMessage&) {}, tooLongName), 0u);
}

TEST(EventHubGuardTest, SubscribeCapsAtMaxPerEvent) {
    EventHub& hub = EventHub::instance();
    // MAX_SUBSCRIPTIONS_PER_EVENT = 1000: clear first (in case a prior run left residue)
    const std::string type = "batch11.cap";
    std::vector<uint64_t> ids;
    for (int i = 0; i < static_cast<int>(wingman::MAX_SUBSCRIPTIONS_PER_EVENT); ++i) {
        uint64_t id = hub.subscribe(type, [](const EventMessage&) {});
        if (id != 0) ids.push_back(id);
    }
    // Once at capacity, subscription 1001 is rejected
    EXPECT_EQ(hub.subscribe(type, [](const EventMessage&) {}), 0u);
    for (uint64_t id : ids) hub.unsubscribe(id);
    // After cleanup, subscribing works again (proving rejection came from the cap, not a corrupted type)
    const uint64_t after = hub.subscribe(type, [](const EventMessage&) {});
    EXPECT_NE(after, 0u);
    hub.unsubscribe(after);
}

TEST(EventHubGuardTest, EmitRejectsEmptyAndOverlongType) {
    EventHub& hub = EventHub::instance();
    // No crash is enough to pass: emit returns early on invalid types (no handler fires, no side effects to assert)
    hub.emit("", {{"k", 1}}, "batch11");
    const std::string tooLong(kMaxType + 1, 'e');
    hub.emit(tooLong, {{"k", 1}}, "batch11");
    SUCCEED();
}

TEST(EventHubGuardTest, EmitRunsOnceHandlerAndSwallowsHandlerException) {
    EventHub& hub = EventHub::instance();
    const std::string type = "batch11.once.emit";
    // once subscription: auto-removed by emit's epilogue after the handler succeeds
    // (event.cpp once chain + successfulOnceIds cleanup block); throwing subscription:
    // the exception is swallowed by catch, without blocking other subscribers of the
    // same type (unordered_map iteration order is unspecified; the test does not rely on it)
    int onceCalls = 0;
    const uint64_t onceId = hub.subscribe(type,
        [&](const EventMessage&) { ++onceCalls; }, "batch11-once", /*once=*/true);
    ASSERT_NE(onceId, 0u);
    int afterThrowCalls = 0;
    const uint64_t throwId = hub.subscribe(type,
        [](const EventMessage&) { throw std::runtime_error("batch11 handler boom"); },
        "batch11-throw");
    const uint64_t afterId = hub.subscribe(type,
        [&](const EventMessage&) { ++afterThrowCalls; }, "batch11-after-throw");
    ASSERT_NE(afterId, 0u);

    hub.emit(type);
    EXPECT_EQ(onceCalls, 1);
    EXPECT_EQ(afterThrowCalls, 1); // the throwing subscriber did not block the "after" subscriber

    // The once subscriber has been auto-removed: the second emit only reaches the persistent subscriber
    hub.emit(type);
    EXPECT_EQ(onceCalls, 1);
    EXPECT_EQ(afterThrowCalls, 2);

    hub.unsubscribe(throwId);
    hub.unsubscribe(afterId);
}
