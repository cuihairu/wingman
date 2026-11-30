#include <gtest/gtest.h>
#include "wingman/hotkey.hpp"
#include "wingman/platform/mock_input.hpp"
#include "wingman/script/module_registry.hpp"
#include "wingman/script/iscript_engine.hpp"
#include <atomic>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <thread>

using namespace wingman;
using platform::KeyCode;
using platform::mock::MockInput;

namespace {
const script::ModuleDescriptor& getHotkeyModule() {
    static std::vector<script::ModuleDescriptor> mods = script::modules::getAllModules();
    for (auto& mod : mods) {
        if (mod.name == "hotkey") return mod;
    }
    return {};
}

// waitFlag polls until the condition holds (2s cap, covering scheduling jitter of multiple polling intervals)
template <typename Pred>
bool waitFlag(Pred&& pred) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return pred();
}

struct ManagerHarness {
    std::shared_ptr<MockInput> input = std::make_shared<MockInput>();
    HotkeyManager manager{input};

    ManagerHarness() {
        input->initialize({});
        manager.start(10);  // 10ms polling, fast test convergence
    }
    ~ManagerHarness() {
        manager.stop();
        input->shutdown();
    }
};
} // anonymous namespace

// ========== Combo parsing ==========

TEST(HotkeyParseTest, ValidCombos) {
    HotkeyCombo c;
    ASSERT_TRUE(parseHotkeyCombo("Ctrl+Shift+A", c));
    EXPECT_TRUE(c.ctrl);
    EXPECT_TRUE(c.shift);
    EXPECT_FALSE(c.alt);
    EXPECT_EQ(c.key, KeyCode::A);

    // Case-insensitive, modifier order-agnostic
    ASSERT_TRUE(parseHotkeyCombo("alt+CTRL+f4", c));
    EXPECT_TRUE(c.alt);
    EXPECT_TRUE(c.ctrl);
    EXPECT_EQ(c.key, KeyCode::F4);

    // Bare main key, Control/Escape aliases, digits
    ASSERT_TRUE(parseHotkeyCombo("F5", c));
    EXPECT_EQ(c.key, KeyCode::F5);
    ASSERT_TRUE(parseHotkeyCombo("Control+Return", c));
    EXPECT_TRUE(c.ctrl);
    EXPECT_EQ(c.key, KeyCode::Enter);
    ASSERT_TRUE(parseHotkeyCombo("9", c));
    EXPECT_EQ(c.key, KeyCode::Num9);
    ASSERT_TRUE(parseHotkeyCombo("PgDn", c));
    EXPECT_EQ(c.key, KeyCode::PageDown);
}

TEST(HotkeyParseTest, InvalidCombos) {
    HotkeyCombo c;
    EXPECT_FALSE(parseHotkeyCombo("", c));
    EXPECT_FALSE(parseHotkeyCombo("Ctrl+", c));          // empty segment
    EXPECT_FALSE(parseHotkeyCombo("Ctrl+Shift", c));     // no main key
    EXPECT_FALSE(parseHotkeyCombo("Ctrl+Ctrl+A", c));    // duplicate modifier
    EXPECT_FALSE(parseHotkeyCombo("Ctrl+Win+A", c));     // Win/Meta explicitly rejected
    EXPECT_FALSE(parseHotkeyCombo("Ctrl+Foo", c));       // unknown key name
    EXPECT_FALSE(parseHotkeyCombo("A+B", c));            // two main keys
    EXPECT_FALSE(parseHotkeyCombo("++", c));             // all-empty segments
}

// ========== Registration failure branches ==========

TEST(HotkeyManagerTest, RegisterRejectsInvalid) {
    ManagerHarness h;
    // Invalid combo text
    EXPECT_EQ(h.manager.registerHotkey("Ctrl+ nonsense", [] {}), 0u);
    // Empty callback
    HotkeyCombo combo;
    combo.key = KeyCode::F5;
    EXPECT_EQ(h.manager.registerHotkey(combo, nullptr), 0u);
    EXPECT_EQ(h.manager.count(), 0u);
}

// ========== Trigger semantics ==========

TEST(HotkeyManagerTest, RisingEdgeFiresOncePerPress) {
    ManagerHarness h;
    std::atomic<int> fires{0};
    const auto id = h.manager.registerHotkey("Ctrl+Shift+P", [&] { ++fires; });
    ASSERT_NE(id, 0u);

    // Main key only (missing modifier) does not trigger
    h.input->keyDown(KeyCode::P);
    EXPECT_FALSE(waitFlag([&] { return fires.load() > 0; }));

    // Add the modifier -> rising edge triggers once
    h.input->keyDown(KeyCode::Control);
    h.input->keyDown(KeyCode::Shift);
    EXPECT_TRUE(waitFlag([&] { return fires.load() == 1; }));

    // Holding does not retrigger (no repeated edge)
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    EXPECT_EQ(fires.load(), 1);

    // Release -> no trigger (falling edge does not trigger), count stays 1
    h.input->keyUp(KeyCode::Control);
    h.input->keyUp(KeyCode::Shift);
    h.input->keyUp(KeyCode::P);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    EXPECT_EQ(fires.load(), 1);

    // Press again -> second trigger
    h.input->keyDown(KeyCode::Control);
    h.input->keyDown(KeyCode::Shift);
    h.input->keyDown(KeyCode::P);
    EXPECT_TRUE(waitFlag([&] { return fires.load() == 2; }));
}

TEST(HotkeyManagerTest, UnregisterStopsFiring) {
    ManagerHarness h;
    std::atomic<int> fires{0};
    const auto id = h.manager.registerHotkey("F7", [&] { ++fires; });
    ASSERT_NE(id, 0u);

    h.input->keyDown(KeyCode::F7);
    EXPECT_TRUE(waitFlag([&] { return fires.load() == 1; }));
    h.input->keyUp(KeyCode::F7);

    EXPECT_TRUE(h.manager.unregister(id));
    EXPECT_FALSE(h.manager.unregister(id));  // duplicate unregister false
    EXPECT_EQ(h.manager.count(), 0u);

    // After unregister, pressing does not trigger (recheck by ID before triggering)
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    h.input->keyDown(KeyCode::F7);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    EXPECT_EQ(fires.load(), 1);
}

TEST(HotkeyManagerTest, CallbackExceptionDoesNotKillWorker) {
    ManagerHarness h;
    std::atomic<int> fires{0};
    // First callback throws
    h.manager.registerHotkey("F8", [] { throw std::runtime_error("boom"); });
    // Normal registration should still trigger -> worker alive
    const auto id = h.manager.registerHotkey("F9", [&] { ++fires; });

    h.input->keyDown(KeyCode::F8);
    h.input->keyDown(KeyCode::F9);
    EXPECT_TRUE(waitFlag([&] { return fires.load() == 1; }));
}

TEST(HotkeyManagerTest, AutoRestartAfterIdle) {
    ManagerHarness h;
    std::atomic<int> fires{0};
    const auto id = h.manager.registerHotkey("F6", [&] { ++fires; });
    ASSERT_NE(id, 0u);
    ASSERT_TRUE(h.manager.isRunning());

    // Unregister clears -> worker self-exits (two polling cycles of margin)
    EXPECT_TRUE(h.manager.unregister(id));
    EXPECT_TRUE(waitFlag([&] { return !h.manager.isRunning(); }));

    // Re-register -> auto-restarts and triggers
    const auto id2 = h.manager.registerHotkey("F6", [&] { ++fires; });
    ASSERT_NE(id2, 0u);
    EXPECT_TRUE(h.manager.isRunning());
    h.input->keyDown(KeyCode::F6);
    EXPECT_TRUE(waitFlag([&] { return fires.load() == 1; }));
}

TEST(HotkeyManagerTest, StopAndRestartExplicit) {
    ManagerHarness h;
    (void)h.manager.registerHotkey("F5", [] {});
    EXPECT_TRUE(h.manager.isRunning());
    h.manager.stop();
    EXPECT_FALSE(h.manager.isRunning());
    h.manager.start(10);
    EXPECT_TRUE(h.manager.isRunning());
    // Repeated stop is harmless
    h.manager.stop();
    EXPECT_FALSE(h.manager.isRunning());
}

// ========== Module registration ==========

TEST(HotkeyModuleTest, RegisteredInAllModules) {
    const auto& mod = getHotkeyModule();
    ASSERT_FALSE(mod.name.empty());
    bool hasRegister = false;
    bool hasUnregister = false;
    for (const auto& f : mod.functions) {
        if (f.name == "register") hasRegister = true;
        if (f.name == "unregister") hasUnregister = true;
    }
    EXPECT_TRUE(hasRegister);
    EXPECT_TRUE(hasUnregister);
}
