/**
 * Android script capability API tests (A2, docs/android-agent-design.md §5.6/§9)
 *
 * registerAndroidApis is pure C++ (sol2 + AndroidHostBridge abstraction):
 * On the desktop it is tested directly with FakeHostBridge (synthetic Bitmap with
 * known pixels + gesture recording); the same source is compiled by NDK. Covers:
 * gesture argument passthrough, missing-bridge degradation, screen queries,
 * findColor hit/tolerance/miss, findImage path resolution, and delay interruption on stop.
 *
 * Test frame: 4x2, first row red/green/blue/white, second row all black; average color (63,63,63).
 */

#include <gtest/gtest.h>

#include "wingman/androidagent/android_script_api.hpp"
#include "wingman/androidagent/android_trigger.hpp"
#include "platform/android/android_host_bridge.hpp"
#include "wingman/vision_ai.hpp"

#include <sol/sol.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using wingman::android::registerAndroidApis;
using wingman::Color;
using wingman::Bitmap;
namespace pab = wingman::platform::android;

namespace {

// Synthetic frame: kept consistent with the class comment above
std::unique_ptr<Bitmap> makeTestFrame() {
    auto frame = std::make_unique<Bitmap>(4, 2);
    frame->setPixel(0, 0, Color(255, 0, 0, 255));
    frame->setPixel(1, 0, Color(0, 255, 0, 255));
    frame->setPixel(2, 0, Color(0, 0, 255, 255));
    frame->setPixel(3, 0, Color(255, 255, 255, 255));
    // The second row stays black by default
    return frame;
}

// Fake bridge: records gesture calls; captureFrame always returns the test frame
class FakeHostBridge : public pab::AndroidHostBridge {
public:
    bool tap(int x, int y, int durationMs) override {
        taps.push_back({x, y, durationMs});
        return true;
    }
    bool swipe(int x1, int y1, int x2, int y2, int durationMs) override {
        swipes.push_back({x1, y1, x2, y2, durationMs});
        return true;
    }
    bool longPress(int x, int y, int durationMs) override {
        longPresses.push_back({x, y, durationMs});
        return true;
    }
    std::unique_ptr<Bitmap> captureFrame() override {
        ++captureCount;
        return makeTestFrame();
    }
    bool screenSize(int& width, int& height) override {
        width = 4;
        height = 2;
        return true;
    }

    struct Tap { int x, y, ms; };
    struct Swipe { int x1, y1, x2, y2, ms; };
    std::vector<Tap> taps;
    std::vector<Swipe> swipes;
    std::vector<Tap> longPresses;
    int captureCount = 0;
};

// Lua state with the wingman table set up (minimal environment isomorphic to runSync internals)
struct ApiEnv {
    sol::state lua;
    std::atomic<bool> stop{false};

    explicit ApiEnv(pab::AndroidHostBridge* bridge,
                    const std::string& filesDir = "") {
        lua.open_libraries(sol::lib::base, sol::lib::string, sol::lib::math,
                           sol::lib::table, sol::lib::os);
        lua["wingman"] = lua.create_table();
        registerAndroidApis(lua, stop, bridge, filesDir);
    }

    // Assert the script has no error (script_pass_on_error: failures return a
    // result instead of throwing, same as ScriptRunner::runSync)
    void eval(const std::string& code) {
        sol::protected_function_result r =
            lua.safe_script(code, sol::script_pass_on_error);
        if (!r.valid()) {
            ADD_FAILURE() << "lua error: " << r.get<sol::error>().what();
        }
    }
};

} // namespace

TEST(AndroidApiTest, GesturePassthroughAndDefaults) {
    FakeHostBridge bridge;
    ApiEnv env(&bridge);

    env.eval(R"(
        assert(wingman.input.tap(10, 20) == true)
        assert(wingman.input.click(30, 40, 80) == true)      -- short-press path
        assert(wingman.input.click(50, 60, 800) == true)     -- >=500 takes the long-press path
        assert(wingman.input.swipe(0, 0, 100, 200) == true)
        assert(wingman.input.longPress(5, 6) == true)
    )");

    ASSERT_EQ(bridge.taps.size(), 2u);
    EXPECT_EQ(bridge.taps[0].x, 10);
    EXPECT_EQ(bridge.taps[0].y, 20);
    EXPECT_EQ(bridge.taps[0].ms, 60);        // default duration
    EXPECT_EQ(bridge.taps[1].x, 30);
    ASSERT_EQ(bridge.longPresses.size(), 2u);
    EXPECT_EQ(bridge.longPresses[0].x, 50);
    EXPECT_EQ(bridge.longPresses[0].ms, 800);
    EXPECT_EQ(bridge.longPresses[1].ms, 600);  // longPress default duration
    ASSERT_EQ(bridge.swipes.size(), 1u);
    EXPECT_EQ(bridge.swipes[0].x2, 100);
    EXPECT_EQ(bridge.swipes[0].ms, 300);       // swipe default duration
}

TEST(AndroidApiTest, MissingBridgeDegradesGracefully) {
    ApiEnv env(nullptr);

    // Lua 5.5 has no global unpack: use table.unpack for the pair
    env.eval(R"(
        assert(wingman.input.tap(1, 2) == false)
        assert(wingman.input.swipe(0, 0, 1, 1) == false)
        assert(wingman.screen.getScreenWidth() == 0)
        assert(wingman.screen.getScreenHeight() == 0)
        assert(wingman.screen.capture() == false)
        assert(wingman.screen.getPixel(0, 0) == nil)
        local r = wingman.screen.findColor(0xFF0000)
        assert(r[1] == nil and r[2] == false)
        assert(wingman.vision.findColor(0xFF0000) == nil)
        assert(wingman.vision.hasColor(0xFF0000) == false)
        assert(wingman.vision.getDominantColor() == nil)
        local m = wingman.vision.findImage('tpl.png')
        assert(m.found == false)
    )");
}

TEST(AndroidApiTest, ScreenQueriesAndDominantColor) {
    FakeHostBridge bridge;
    ApiEnv env(&bridge);

    env.eval(R"(
        assert(wingman.screen.getScreenWidth() == 4)
        assert(wingman.screen.getScreenHeight() == 2)
        assert(wingman.screen.capture() == true)
        p = wingman.screen.getPixel(0, 0)
        assert(p.r == 255 and p.g == 0 and p.b == 0 and p.a == 255)
        d = wingman.vision.getDominantColor()
        -- Average color: each channel (255+255)/8 = 63 (second black row excluded)
        assert(d.r == 63 and d.g == 63 and d.b == 63)
    )");
    // capture/getPixel/getDominantColor each capture one frame; size queries do not use captureFrame
    EXPECT_EQ(bridge.captureCount, 3);
}

TEST(AndroidApiTest, FindColorHitToleranceAndMiss) {
    FakeHostBridge bridge;
    ApiEnv env(&bridge);

    env.eval(R"(
        -- hit: integer 0xRRGGBB
        local pt, found = table.unpack(wingman.screen.findColor(0x00FF00))
        assert(found and pt.x == 1 and pt.y == 0)
        -- hit: {r,g,b} table form
        local pt2 = wingman.vision.findColor({r = 255, g = 0, b = 0})
        assert(pt2 and pt2.x == 0 and pt2.y == 0)
        -- hit within tolerance (dark gray 10,10,10 vs black, tolerance 20)
        assert(wingman.vision.hasColor(0x0A0A0A, 20) == true)
        -- miss outside tolerance
        assert(wingman.vision.hasColor(0x0A0A0A, 5) == false)
        -- hit limited to a region
        local pt3 = wingman.vision.findColor(0x0000FF, 10, {x = 2, y = 0, width = 1, height = 1})
        assert(pt3 and pt3.x == 2)
        -- colors outside the region cannot be found
        local pt4 = wingman.vision.findColor(0xFF0000, 10, {x = 2, y = 0, width = 2, height = 2})
        assert(pt4 == nil)
        -- findAllColors returns multiple points (4 black pixels)
        local blacks = wingman.vision.findAllColors(0x000000, 10)
        assert(#blacks == 4)
    )");
}

TEST(AndroidApiTest, FindImageMissingTemplateReportsNotFound) {
    // lua_tests has no vision config; template loading only supports BMP and is
    // covered in depth by image_analyzer_test.cpp; here we verify path resolution + not-found semantics
    FakeHostBridge bridge;
    ApiEnv env(&bridge, "/data/templates");

    env.eval(R"(
        local m = wingman.vision.findImage('missing.png', 0.9)
        assert(m.found == false)
        local r = wingman.screen.findImage('missing.png')
        assert(r[1] == nil and r[2] == false)
    )");
}

TEST(AndroidApiTest, DelayInterruptsOnStop) {
    ApiEnv env(nullptr);
    env.stop.store(false);

    sol::protected_function_result result;
    std::thread scriptThread([&] {
        // The lua_State is single-threaded: only this thread touches lua; the main thread only changes the stop flag
        result = env.lua.safe_script("wingman.input.delay(5000)",
                                     sol::script_pass_on_error);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    env.stop.store(true);
    scriptThread.join();

    // The 5000ms delay is interrupted at ~150ms by the stop flag (a slice checkpoint throws "script stopped")
    ASSERT_FALSE(result.valid());
    const std::string error = result.get<sol::error>().what();
    EXPECT_NE(error.find("script stopped"), std::string::npos);
}

// ===== AI vision recognition (provider path, same shape as the desktop vision module)=====
// VisionAi config is a process-level static: cases that configure baseUrl must
// reset at teardown to avoid polluting the HTTP path of later cases

TEST(AndroidApiTest, AiSetupValidatesAndStatusShape) {
    ApiEnv env(nullptr);

    env.eval(R"(
        assert(wingman.vision.aiSetup({ model = "m" }) == false)             -- missing baseUrl
        assert(wingman.vision.aiSetup({ baseUrl = "http://x/v1" }) == false) -- missing model
        assert(wingman.vision.aiSetup({
            baseUrl = "http://x/v1", model = "m",
            apiKeyEnc = "enc" }) == false)                                   -- ciphertext key
        -- Local ONNX provider: always false on Android (onnxruntime NDK not wired up);
        -- all table-form fields pass through the labels/minConfidence parsing branch
        assert(wingman.vision.aiSetupLocal({
            modelPath = "/nonexistent.onnx",
            labels = { "button", "input" },
            minConfidence = 0.6 }) == false)
        local st = wingman.vision.aiSetupStatus()
        assert(type(st.configured) == "boolean")
        assert(st.localMode == false)
        assert(type(st.hasKey) == "boolean")
        assert(type(st.lastError) == "string")
    )");

    wingman::VisionAi::reset();
}

#ifdef WINGMAN_ENABLE_VISION
TEST(AndroidApiTest, AiLocateCapturesFrameThroughBridge) {
    FakeHostBridge bridge;
    ApiEnv env(&bridge);

    // Port 1 refuses immediately: capture-frame -> HTTP link verification does not call out
    env.eval(R"(
        assert(wingman.vision.aiSetup({
            baseUrl = "http://127.0.0.1:1", model = "test-model",
            apiKey = "sk-test", timeoutSeconds = 2 }) == true)
        local st = wingman.vision.aiSetupStatus()
        assert(st.configured == true)
        local r = wingman.vision.aiLocate("login button")
        assert(r.found == false)
        assert(#r.error > 0)
    )");

    // Strong evidence for the adopted path: locate captures a frame via captureFrame
    EXPECT_EQ(bridge.captureCount, 1);
    wingman::VisionAi::reset();
}

TEST(AndroidApiTest, AiLocateRegionPassedThrough) {
    FakeHostBridge bridge;
    ApiEnv env(&bridge);

    env.eval(R"(
        assert(wingman.vision.aiSetup({
            baseUrl = "http://127.0.0.1:1", model = "test-model",
            timeoutSeconds = 2 }) == true)
        local r = wingman.vision.aiLocate("icon", { x = 0, y = 0, width = 2, height = 1 })
        assert(r.found == false)
    )");

    // AndroidCaptureSource region cropping: 2x1 region from a 4x2 frame
    EXPECT_EQ(bridge.captureCount, 1);
    wingman::VisionAi::reset();
}

TEST(AndroidApiTest, AiElementsCapturesFrameThroughBridge) {
    FakeHostBridge bridge;
    ApiEnv env(&bridge);

    // Batched elements: same provider path (port 1 refuses -> empty batch + distinguishable error)
    env.eval(R"(
        assert(wingman.vision.aiSetup({
            baseUrl = "http://127.0.0.1:1", model = "test-model",
            timeoutSeconds = 2 }) == true)
        local r = wingman.vision.aiElements("clickable button")
        assert(r.found == false)
        assert(#r.error > 0)
        local all = wingman.vision.aiElements("")   -- empty desc = list all
        assert(all.found == false)
    )");

    // Each of the two calls captures a frame once via captureFrame
    EXPECT_EQ(bridge.captureCount, 2);
    wingman::VisionAi::reset();
}
#else
TEST(AndroidApiTest, AiSetupStubSemanticsMatchesDesktopStub) {
    ApiEnv env(nullptr);

    // Desktop vision_stub same semantics: setup body always returns true, isConfigured always
    // false, locate always an empty box (error string empty)
    env.eval(R"(
        assert(wingman.vision.aiSetup({
            baseUrl = "http://x/v1", model = "m" }) == true)
        local st = wingman.vision.aiSetupStatus()
        assert(st.configured == false)
        local r = wingman.vision.aiLocate("login button")
        assert(r.found == false)
        local e = wingman.vision.aiElements("login button")
        assert(e.found == false)
        assert(type(e.elements) == "table" and #e.elements == 0)  -- stub empty batch (lastError always empty, not error form)
    )");

    wingman::VisionAi::reset();
}
#endif

// ========== wingman.trigger (declarative trigger bindings; fine-grained engine tests are
// in android_trigger_test.cpp, here we pin the Lua surface shape and bad-definition rejection) ==========

TEST(AndroidApiTest, TriggerLuaRejectsBadDefs) {
    FakeHostBridge bridge;
    ApiEnv env(&bridge);

    env.eval(R"(
        assert(wingman.trigger.add("t_lua_bad_a", {
            conditions = { { type = "unknown_type" } },
            actions = { { type = "tap", x = 1, y = 1 } },
        }) == false)                                        -- unknown condition type
        assert(wingman.trigger.add("t_lua_bad_b", {
            conditions = { { type = "timer" } },            -- timer missing ms
            actions = { { type = "tap", x = 1, y = 1 } },
        }) == false)
        assert(wingman.trigger.add("t_lua_bad_c", {
            conditions = { { type = "timer", ms = 100 } },  -- missing actions
        }) == false)
        assert(wingman.trigger.add("t_lua_bad_d", {
            conditions = { { type = "color_found" } },      -- color condition missing color
            actions = { { type = "tap", x = 1, y = 1 } },
        }) == false)
        assert(wingman.trigger.count() == 0)                -- all rejected, none registered
    )");
}

TEST(AndroidApiTest, TriggerLuaTimerFiresTap) {
    FakeHostBridge bridge;
    ApiEnv env(&bridge);

    env.eval(R"(
        assert(wingman.trigger.add("t_lua_timer", {
            checkIntervalMs = 50, maxTriggers = 1,
            conditions = { { type = "timer", ms = 100 } },
            actions = { { type = "tap", x = 3, y = 1 } },
        }) == true)
        assert(wingman.trigger.start("t_lua_timer") == true)
        assert(wingman.trigger.isRunning("t_lua_timer") == true)
    )");

    auto& mgr = wingman::android::AndroidTriggerManager::instance();
    const auto fired = [&] { return mgr.getTriggerCount("t_lua_timer") >= 1; };
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
    while (std::chrono::steady_clock::now() < deadline && !fired()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ASSERT_TRUE(fired());
    // maxTriggers=1 self-stops; clear the field (singleton lives across cases)
    mgr.stopAll();
    ASSERT_TRUE(mgr.remove("t_lua_timer"));
    ASSERT_EQ(bridge.taps.size(), 1u);
    EXPECT_EQ(bridge.taps[0].x, 3);
    EXPECT_EQ(bridge.taps[0].y, 1);
}
