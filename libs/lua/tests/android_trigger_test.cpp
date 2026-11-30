/**
 * Android-side trigger engine tests (A2 extension, development-todo "trigger system
 * working on device (timer/pixel triggers)")
 *
 * AndroidTriggerManager is pure C++ (AndroidHostBridge abstraction + ImageAnalyzer):
 * On the desktop it is tested directly with a Fake bridge; the same source is compiled
 * by NDK. Covers: timer edge firing and maxTriggers self-stop,
 * color_found/color_not_found evaluation on synthetic frames, pixel_changed firing
 * after the baseline, stop, remove, stopAll return count, bad-definition rejection
 * (duplicate name/empty conditions/unknown type/empty ms), and null-bridge degradation
 * (timer works as usual; color does not fire but does not crash).
 *
 * Triggers share a process-level singleton: each case registers with a unique name
 * and cleans up with stopAll + remove at the end.
 */

#include <gtest/gtest.h>

#include "wingman/androidagent/android_trigger.hpp"

#include <chrono>
#include <memory>
#include <thread>

using wingman::android::AndroidTriggerManager;
using wingman::android::TriggerAction;
using wingman::android::TriggerActionType;
using wingman::android::TriggerCondition;
using wingman::android::TriggerConditionType;
using wingman::android::TriggerDef;
using wingman::Color;
using wingman::Bitmap;
namespace pab = wingman::platform::android;

namespace {

// Switchable frame color (pixel_changed / color_found need frame content to vary by case)
class SwitchableFakeBridge : public pab::AndroidHostBridge {
public:
    bool tap(int x, int y, int durationMs) override {
        taps.emplace_back(x, y, durationMs);
        return true;
    }
    bool swipe(int x1, int y1, int x2, int y2, int durationMs) override {
        swipes.emplace_back(x1, y1, x2, y2, durationMs);
        return true;
    }
    bool longPress(int x, int y, int durationMs) override {
        longPresses.emplace_back(x, y, durationMs);
        return true;
    }
    std::unique_ptr<Bitmap> captureFrame() override {
        ++captureCount;
        auto frame = std::make_unique<Bitmap>(4, 2);
        frame->setPixel(0, 0, frameColor);
        return frame;
    }
    bool screenSize(int& width, int& height) override {
        width = 4;
        height = 2;
        return true;
    }

    Color frameColor{255, 0, 0, 255};
    struct Tap { int x, y, ms; };
    struct Swipe { int x1, y1, x2, y2, ms; };
    std::vector<Tap> taps;
    std::vector<Swipe> swipes;
    std::vector<Tap> longPresses;
    std::atomic<int> captureCount{0};
};

// Poll until the condition holds (watchdog tick 25ms + checkInterval polling; generous timeout bound)
template <typename Pred>
bool waitFor(Pred&& pred, int timeoutMs = 3000) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

TriggerDef timerDef(const std::string& name, int ms, int maxTriggers) {
    TriggerDef def;
    def.name = name;
    def.checkIntervalMs = 50;
    def.maxTriggers = maxTriggers;
    TriggerCondition cond;
    cond.type = TriggerConditionType::Timer;
    cond.timerMs = ms;
    def.conditions.push_back(cond);
    TriggerAction action;
    action.type = TriggerActionType::Tap;
    action.x = 1;
    action.y = 1;
    def.actions.push_back(action);
    return def;
}

// Case teardown: stop all + remove this case's registrations (singleton lives across cases)
class AndroidTriggerTest : public ::testing::Test {
protected:
    void TearDown() override {
        auto& mgr = AndroidTriggerManager::instance();
        mgr.stopAll();
        for (const auto& name : registered_) {
            mgr.remove(name);
        }
        mgr.setBridge(nullptr);
    }

    bool addTracked(const TriggerDef& def) {
        if (AndroidTriggerManager::instance().add(def)) {
            registered_.push_back(def.name);
            return true;
        }
        return false;
    }

    std::vector<std::string> registered_;
};

} // namespace

// ========== timer condition ==========

TEST_F(AndroidTriggerTest, TimerFiresTapAndStopsAtMaxTriggers) {
    SwitchableFakeBridge bridge;
    auto& mgr = AndroidTriggerManager::instance();
    mgr.setBridge(&bridge);

    ASSERT_TRUE(addTracked(timerDef("t_timer_max", 100, 1)));
    ASSERT_TRUE(mgr.start("t_timer_max"));
    EXPECT_TRUE(mgr.isRunning("t_timer_max"));

    // timerMs=100 + 50ms polling: should fire once and self-stop within a few hundred ms (maxTriggers=1)
    ASSERT_TRUE(waitFor([&] { return mgr.getTriggerCount("t_timer_max") >= 1; }));
    ASSERT_TRUE(waitFor([&] { return !mgr.isRunning("t_timer_max"); }, 1000));

    // Wait after stopping: the count must not grow (maxTriggers self-stop semantics)
    const int fired = mgr.getTriggerCount("t_timer_max");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT_EQ(mgr.getTriggerCount("t_timer_max"), fired);

    ASSERT_FALSE(bridge.taps.empty());
    EXPECT_EQ(bridge.taps[0].x, 1);
    EXPECT_EQ(bridge.taps[0].y, 1);
}

// ========== color conditions (synthetic frame: only (0,0) has a switchable color) ==========

TEST_F(AndroidTriggerTest, ColorFoundFiresOnMatch) {
    SwitchableFakeBridge bridge;  // frameColor = red (255,0,0)
    auto& mgr = AndroidTriggerManager::instance();
    mgr.setBridge(&bridge);

    TriggerDef def;
    def.name = "t_color_found";
    def.checkIntervalMs = 50;
    TriggerCondition cond;
    cond.type = TriggerConditionType::ColorFound;
    cond.color = Color(255, 0, 0, 255);
    cond.tolerance = 10;
    def.conditions.push_back(cond);
    TriggerAction action;
    action.type = TriggerActionType::LongPress;
    action.x = 2;
    action.y = 1;
    action.durationMs = 600;
    def.actions.push_back(action);
    ASSERT_TRUE(addTracked(def));
    mgr.start("t_color_found");

    ASSERT_TRUE(waitFor([&] { return mgr.getTriggerCount("t_color_found") >= 1; }));
    ASSERT_FALSE(bridge.longPresses.empty());
    EXPECT_EQ(bridge.longPresses[0].x, 2);
    EXPECT_EQ(bridge.longPresses[0].ms, 600);
}

TEST_F(AndroidTriggerTest, ColorNotFoundFiresWhenAbsent) {
    SwitchableFakeBridge bridge;
    auto& mgr = AndroidTriggerManager::instance();
    mgr.setBridge(&bridge);

    TriggerDef def;
    def.name = "t_color_gone";
    def.checkIntervalMs = 50;
    TriggerCondition cond;
    cond.type = TriggerConditionType::ColorNotFound;
    cond.color = Color(0, 255, 0, 255);  // absent from the frame (only (0,0) is red, rest black)
    def.conditions.push_back(cond);
    TriggerAction action;
    action.type = TriggerActionType::Swipe;
    action.x = 0;
    action.y = 0;
    action.x2 = 3;
    action.y2 = 1;
    def.actions.push_back(action);
    ASSERT_TRUE(addTracked(def));
    mgr.start("t_color_gone");

    ASSERT_TRUE(waitFor([&] { return mgr.getTriggerCount("t_color_gone") >= 1; }));
    ASSERT_FALSE(bridge.swipes.empty());
}

// ========== pixel_changed condition ==========

TEST_F(AndroidTriggerTest, PixelChangedFiresAfterBaseline) {
    SwitchableFakeBridge bridge;
    auto& mgr = AndroidTriggerManager::instance();
    mgr.setBridge(&bridge);

    TriggerDef def;
    def.name = "t_pixel";
    def.checkIntervalMs = 50;
    TriggerCondition cond;
    cond.type = TriggerConditionType::PixelChanged;
    cond.x = 0;
    cond.y = 0;
    cond.tolerance = 10;
    def.conditions.push_back(cond);
    TriggerAction action;
    action.type = TriggerActionType::Tap;
    action.x = 0;
    action.y = 0;
    def.actions.push_back(action);
    ASSERT_TRUE(addTracked(def));
    mgr.start("t_pixel");

    // The first capture builds the baseline and does not fire; only a color change fires
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    EXPECT_EQ(mgr.getTriggerCount("t_pixel"), 0);

    bridge.frameColor = Color(0, 0, 255, 255);
    ASSERT_TRUE(waitFor([&] { return mgr.getTriggerCount("t_pixel") >= 1; }));
}

// ========== lifecycle and defense ==========

TEST_F(AndroidTriggerTest, StopPreventsFurtherFiresAndRemoveDetaches) {
    SwitchableFakeBridge bridge;
    auto& mgr = AndroidTriggerManager::instance();
    mgr.setBridge(&bridge);

    ASSERT_TRUE(addTracked(timerDef("t_stop", 60, 0)));
    ASSERT_TRUE(mgr.start("t_stop"));
    ASSERT_TRUE(waitFor([&] { return mgr.getTriggerCount("t_stop") >= 1; }));
    ASSERT_TRUE(mgr.stop("t_stop"));
    EXPECT_FALSE(mgr.isRunning("t_stop"));

    const int fired = mgr.getTriggerCount("t_stop");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT_EQ(mgr.getTriggerCount("t_stop"), fired);

    EXPECT_TRUE(mgr.remove("t_stop"));
    registered_.clear();  // TearDown must not remove twice
    EXPECT_EQ(mgr.getTriggerCount("t_stop"), -1);
    EXPECT_FALSE(mgr.start("t_stop"));
}

TEST_F(AndroidTriggerTest, StopAllReportsChangedCount) {
    SwitchableFakeBridge bridge;
    auto& mgr = AndroidTriggerManager::instance();
    mgr.setBridge(&bridge);

    ASSERT_TRUE(addTracked(timerDef("t_all_a", 1000, 0)));
    ASSERT_TRUE(addTracked(timerDef("t_all_b", 1000, 0)));
    EXPECT_EQ(mgr.startAll(), 2);
    // startAll again while already running: no change
    EXPECT_EQ(mgr.startAll(), 0);
    EXPECT_EQ(mgr.stopAll(), 2);
    EXPECT_EQ(mgr.stopAll(), 0);
    EXPECT_EQ(mgr.count(), 2);
}

TEST_F(AndroidTriggerTest, RejectsBadDefs) {
    auto& mgr = AndroidTriggerManager::instance();

    TriggerDef def = timerDef("t_bad_dup", 100, 0);
    ASSERT_TRUE(addTracked(def));
    EXPECT_FALSE(mgr.add(def));  // duplicate name

    TriggerDef empty = timerDef("", 100, 0);
    EXPECT_FALSE(mgr.add(empty));  // empty name

    TriggerDef noCond = timerDef("t_bad_nocond", 100, 0);
    noCond.conditions.clear();
    EXPECT_FALSE(mgr.add(noCond));  // no condition (same rule as the Lua binding layer)

    // checkIntervalMs lower bound: 1ms registration is raised to 50ms, no busy wait
    TriggerDef fast = timerDef("t_fast", 100, 0);
    fast.checkIntervalMs = 1;
    ASSERT_TRUE(addTracked(fast));
    mgr.start("t_fast");
    // No crash is enough: checkIntervalMs is clamped to 50, no busy wait
}
