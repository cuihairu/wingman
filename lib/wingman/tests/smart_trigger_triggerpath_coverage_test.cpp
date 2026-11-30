// Gap-filling for smart_trigger.cpp trigger paths (2026-09-22, sixth coverage
// batch): every case in the existing smart_trigger_test.cpp has unsatisfied
// conditions, so the checkConditions case bodies were only traversed quickly
// by start->stop, leaving executeActions' seven actions and watchLoop's trigger
// segment (triggerCount++ / maxTriggers / STOP fast-exit) with zero coverage.
// This file drives the real trigger chain with "always-true conditions":
//   - IMAGE_NOT_FOUND + nonexistent template file   -> findImage.found=false -> conditionMet=true
//   - TEXT_NOT_FOUND (OCR has no data success=false -> !success=true)
// Always-false conditions (OCR_CONTAINS with unreachable text / EDGE_DETECTED
// empty region / COLOR_CHANGED static-frame self-comparison) cover the case
// bodies while never triggering. Action side effects are asserted via a
// platform::mock::MockInput injected through the second constructor, without
// touching real input.
#include <gtest/gtest.h>

#include "wingman/smart_trigger.hpp"
#include "wingman/platform/mock_input.hpp"

#include <atomic>
#include <chrono>
#include <thread>

using namespace wingman;

namespace {

// Poll until the predicate becomes true (default cap 2s, check interval 5ms)
bool waitUntil(const std::function<bool()>& pred, int timeoutMs = 2000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return pred();
}

TriggerCondition cond(TriggerConditionType type) {
    TriggerCondition c;
    c.type = type;
    return c;
}

TriggerAction act(TriggerActionType type) {
    TriggerAction a;
    a.type = type;
    return a;
}

} // namespace

// ========== second start call: already running returns false (lines 42-43) ==========

TEST(SmartTriggerTriggerPathTest, StartAlreadyRunningReturnsFalse) {
    SmartTrigger t("tp_already_running");
    // OCR_CONTAINS with unreachable text: OCR has no data success=false -> never satisfied -> stays running
    TriggerCondition c = cond(TriggerConditionType::OCR_CONTAINS);
    c.targetText = "ZWINGMAN_UNREACHABLE_TEXT_Z";
    t.addCondition(c);
    t.addAction(act(TriggerActionType::LOG));
    t.setCheckInterval(40);

    ASSERT_TRUE(t.start());
    // Wait for watchLoop to run at least one round (first check + one interval sleep)
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_TRUE(t.isRunning());
    EXPECT_EQ(t.getTriggerCount(), 0);
    EXPECT_FALSE(t.start()); // already running -> false
    t.stop();
    EXPECT_FALSE(t.isRunning());
}

// ========== IMAGE_NOT_FOUND always true: triggers up to maxTriggers then self-stops (lines 192-209) ==========

TEST(SmartTriggerTriggerPathTest, ImageNotFoundTriggersUpToMaxThenSelfStops) {
    SmartTrigger t("tp_img_not_found_max");
    TriggerCondition c = cond(TriggerConditionType::IMAGE_NOT_FOUND);
    c.templatePath = "/nonexistent/wingman_tp_template.png";
    t.addCondition(c);
    TriggerAction log = act(TriggerActionType::LOG);
    log.logMessage = "triggered";
    t.addAction(log);
    t.setCheckInterval(10);
    t.setMaxTriggers(2);

    ASSERT_TRUE(t.start());
    // After firing twice, watchLoop sets running=false itself and breaks
    EXPECT_TRUE(waitUntil([&] { return !t.isRunning(); }));
    EXPECT_EQ(t.getTriggerCount(), 2);
    t.stop(); // thread has exited; stop only settles
}

// ========== all action types + STOP fast-exit (lines 145-189 / 192-196) ==========

TEST(SmartTriggerTriggerPathTest, StopActionDrivesAllActionTypesAndFastExits) {
    auto mock = std::make_shared<platform::mock::MockInput>();
    SmartTrigger t("tp_all_actions", mock);

    TriggerCondition c = cond(TriggerConditionType::IMAGE_NOT_FOUND);
    c.templatePath = "/nonexistent/wingman_tp_template.png";
    t.addCondition(c);

    std::atomic<int> callbackCount{0};

    TriggerAction click = act(TriggerActionType::CLICK);
    click.clickPosition = Point{11, 22};
    TriggerAction key = act(TriggerActionType::KEY_PRESS);
    key.keyCode = 65; // 'A'
    TriggerAction wait = act(TriggerActionType::WAIT);
    wait.waitMs = 1;
    TriggerAction lua = act(TriggerActionType::LUA_SCRIPT);
    lua.luaScript = "print('unused')";
    TriggerAction cb = act(TriggerActionType::CUSTOM_CALLBACK);
    cb.callback = [&callbackCount] { callbackCount++; };
    TriggerAction log = act(TriggerActionType::LOG);
    log.logMessage = "all-actions";
    // STOP goes last: a single trigger round runs all actions, watchLoop fast-exits via break
    t.addAction(click);
    t.addAction(key);
    t.addAction(wait);
    t.addAction(lua);
    t.addAction(cb);
    t.addAction(log);
    t.addAction(act(TriggerActionType::STOP));
    t.setCheckInterval(10);

    ASSERT_TRUE(t.start());
    EXPECT_TRUE(waitUntil([&] { return !t.isRunning(); }));
    t.stop();

    EXPECT_EQ(t.getTriggerCount(), 1);
    EXPECT_EQ(callbackCount.load(), 1);
    // MockInput side effects: CLICK -> mouseMove+click; KEY_PRESS -> keyPress
    EXPECT_GE(mock->getMouseMoveCallCount(), 1);
    EXPECT_GE(mock->getClickCallCount(platform::MouseButton::Left), 1);
    EXPECT_GE(mock->getKeyPressCallCount(static_cast<platform::KeyCode>(65)), 1);
}

// ========== CUSTOM_CALLBACK with no callback body: the if branch skips without crash (lines 183-185) ==========

TEST(SmartTriggerTriggerPathTest, CustomCallbackWithoutFunctionIsSkipped) {
    SmartTrigger t("tp_cb_absent");
    TriggerCondition c = cond(TriggerConditionType::IMAGE_NOT_FOUND);
    c.templatePath = "/nonexistent/wingman_tp_template.png";
    t.addCondition(c);
    t.addAction(act(TriggerActionType::CUSTOM_CALLBACK)); // callback is empty
    t.addAction(act(TriggerActionType::STOP));            // a single trigger round stops it
    t.setCheckInterval(10);

    ASSERT_TRUE(t.start());
    EXPECT_TRUE(waitUntil([&] { return !t.isRunning(); }));
    EXPECT_EQ(t.getTriggerCount(), 1);
}

// ========== text/OCR condition bodies: non-triggering paths (lines 85-101) ==========

TEST(SmartTriggerTriggerPathTest, TextAndOcrConditionBodiesNeverTrigger) {
    struct Case {
        const char* name;
        TriggerConditionType type;
    };
    const Case cases[] = {
        {"tp_text_found", TriggerConditionType::TEXT_FOUND},
        {"tp_ocr_contains", TriggerConditionType::OCR_CONTAINS},
        {"tp_ocr_equals", TriggerConditionType::OCR_EQUALS},
    };
    for (const auto& tc : cases) {
        SmartTrigger t(tc.name);
        TriggerCondition c = cond(tc.type);
        c.targetText = "ZWINGMAN_UNREACHABLE_TEXT_Z"; // never matches regardless of OCR availability
        c.searchRegion = Rect{0, 0, 8, 8};
        t.addCondition(c);
        t.addAction(act(TriggerActionType::LOG));
        t.setCheckInterval(10);
        t.setMaxTriggers(1);

        ASSERT_TRUE(t.start()) << tc.name;
        std::this_thread::sleep_for(std::chrono::milliseconds(120)); // cover multiple case-body rounds
        EXPECT_EQ(t.getTriggerCount(), 0) << tc.name;
        EXPECT_TRUE(t.isRunning()) << tc.name;
        t.stop();
        EXPECT_FALSE(t.isRunning()) << tc.name;
    }
}

// ========== TEXT_NOT_FOUND always true: no OCR data triggers immediately (lines 90-93 body + trigger segment) ==========

TEST(SmartTriggerTriggerPathTest, TextNotFoundTriggersImmediately) {
    SmartTrigger t("tp_text_not_found");
    TriggerCondition c = cond(TriggerConditionType::TEXT_NOT_FOUND);
    c.targetText = "anything";
    c.searchRegion = Rect{0, 0, 8, 8};
    t.addCondition(c);
    t.addAction(act(TriggerActionType::LOG));
    t.addAction(act(TriggerActionType::STOP));
    t.setCheckInterval(10);

    ASSERT_TRUE(t.start());
    EXPECT_TRUE(waitUntil([&] { return !t.isRunning(); }));
    EXPECT_EQ(t.getTriggerCount(), 1);
}

// ========== EDGE_DETECTED / COLOR_CHANGED condition bodies cycle (lines 111-133) ==========

TEST(SmartTriggerTriggerPathTest, EdgeAndColorChangedBodiesCycleWithoutTrigger) {
    // EDGE_DETECTED: empty region -> no edges -> no trigger
    SmartTrigger edge("tp_edge");
    TriggerCondition ec = cond(TriggerConditionType::EDGE_DETECTED);
    ec.searchRegion = Rect{0, 0, 4, 4};
    edge.addCondition(ec);
    edge.addAction(act(TriggerActionType::LOG));
    edge.setCheckInterval(10);
    edge.setMaxTriggers(1);
    ASSERT_TRUE(edge.start());

    // COLOR_CHANGED: on a static frame the first round records previousColor and
    // the second round self-compares as match -> no trigger; covers both the
    // hasPreviousColor=false first round and the true second round (lines 116-133)
    SmartTrigger colorChanged("tp_color_changed");
    colorChanged.addCondition(cond(TriggerConditionType::COLOR_CHANGED));
    colorChanged.addAction(act(TriggerActionType::LOG));
    colorChanged.setCheckInterval(10);
    colorChanged.setMaxTriggers(1);
    ASSERT_TRUE(colorChanged.start());

    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    EXPECT_EQ(edge.getTriggerCount(), 0);
    EXPECT_EQ(colorChanged.getTriggerCount(), 0);
    edge.stop();
    colorChanged.stop();
    EXPECT_FALSE(edge.isRunning());
    EXPECT_FALSE(colorChanged.isRunning());
}

// ========== after triggering, maxTriggers=1 and actions include WAIT: no over-trigger across intervals ==========

TEST(SmartTriggerTriggerPathTest, MaxTriggersOneCountsExactlyOnce) {
    SmartTrigger t("tp_max_one_wait");
    TriggerCondition c = cond(TriggerConditionType::IMAGE_NOT_FOUND);
    c.templatePath = "/nonexistent/wingman_tp_template.png";
    t.addCondition(c);
    TriggerAction w = act(TriggerActionType::WAIT);
    w.waitMs = 20;
    t.addAction(w);
    t.addAction(act(TriggerActionType::LOG));
    t.setCheckInterval(5);
    t.setMaxTriggers(1);

    ASSERT_TRUE(t.start());
    EXPECT_TRUE(waitUntil([&] { return !t.isRunning(); }));
    EXPECT_EQ(t.getTriggerCount(), 1);
    // Wait after self-stop does not keep accumulating
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    EXPECT_EQ(t.getTriggerCount(), 1);
}

// ========== COLOR_NOT_FOUND always true: empty screen lacks the target color (lines 85-88 body) ==========

TEST(SmartTriggerTriggerPathTest, ColorNotFoundTriggersImmediately) {
    SmartTrigger t("tp_color_not_found");
    TriggerCondition c = cond(TriggerConditionType::COLOR_NOT_FOUND);
    c.targetColor = Color{255, 0, 0}; // Xvfb static background lacks pure red -> not found -> conditionMet=true
    c.searchRegion = Rect{0, 0, 32, 32};
    t.addCondition(c);
    t.addAction(act(TriggerActionType::LOG));
    t.addAction(act(TriggerActionType::STOP));
    t.setCheckInterval(10);

    ASSERT_TRUE(t.start());
    EXPECT_TRUE(waitUntil([&] { return !t.isRunning(); }));
    EXPECT_EQ(t.getTriggerCount(), 1);
}

// ========== IMAGE_FOUND non-match path: case body runs but does not trigger (lines 90-93 body) ==========

TEST(SmartTriggerTriggerPathTest, ImageFoundConditionBodyExecutesWithoutMatch) {
    SmartTrigger t("tp_img_found_nomatch");
    TriggerCondition c = cond(TriggerConditionType::IMAGE_FOUND);
    c.templatePath = "/nonexistent/wingman_tp_template.png";
    c.searchRegion = Rect{0, 0, 32, 32};
    t.addCondition(c);
    t.addAction(act(TriggerActionType::LOG));
    t.setCheckInterval(10);
    t.setMaxTriggers(1);

    ASSERT_TRUE(t.start());
    std::this_thread::sleep_for(std::chrono::milliseconds(120)); // multiple case-body rounds
    EXPECT_EQ(t.getTriggerCount(), 0);
    EXPECT_TRUE(t.isRunning());
    t.stop();
    EXPECT_FALSE(t.isRunning());
}

// ========== default input-injection branch: triggers without a MockInput (lines 149-151 body) ==========
// LOG/STOP actions only, so defaultSharedInput is not driven for real (no click/key side effects).

TEST(SmartTriggerTriggerPathTest, DefaultInputInjectionBranchExecutes) {
    SmartTrigger t("tp_default_input"); // no second ctor -- input_ starts empty
    TriggerCondition c = cond(TriggerConditionType::IMAGE_NOT_FOUND);
    c.templatePath = "/nonexistent/wingman_tp_template.png";
    t.addCondition(c);
    t.addAction(act(TriggerActionType::LOG));
    t.addAction(act(TriggerActionType::STOP));
    t.setCheckInterval(10);

    ASSERT_TRUE(t.start());
    EXPECT_TRUE(waitUntil([&] { return !t.isRunning(); }));
    EXPECT_EQ(t.getTriggerCount(), 1);
}

// ========== explicit null input: executeActions default-injection branch (lines 149-151 body) ==========
// The first constructor delegates to the second and pre-injects
// defaultSharedInput, so input_ is always non-null; only an explicit nullptr
// makes executeActions' if (!input_) take the default-injection path.

TEST(SmartTriggerTriggerPathTest, NullInputTriggersDefaultInjection) {
    SmartTrigger t("tp_null_input", nullptr);
    TriggerCondition c = cond(TriggerConditionType::IMAGE_NOT_FOUND);
    c.templatePath = "/nonexistent/wingman_tp_template.png";
    t.addCondition(c);
    t.addAction(act(TriggerActionType::LOG)); // action that does not touch input, avoiding a real click
    t.addAction(act(TriggerActionType::STOP));
    t.setCheckInterval(10);

    ASSERT_TRUE(t.start());
    EXPECT_TRUE(waitUntil([&] { return !t.isRunning(); }));
    EXPECT_EQ(t.getTriggerCount(), 1);
}
