// hotkey script module bridge end-to-end test: direct ModuleDescriptor function calls (same
// script_modules_test pattern). Parameter validation / thread-safety gating / register-unregister bookkeeping are identical across platforms
// (Windows CI is the only codecov data source; this file compiles unconditionally, platform differences stay in-file
// branches -- same precedent as system_watcher_test.cpp); callback body triggering on Linux goes through
// defaultSharedInput (XTEST synthetic keys) driving the defaultInstance polling thread:
// comboDown reads key state via XQueryKeymap; XTEST injection is visible to polling. Without an X environment
// GTEST_SKIP. 2026-11-12 coverage gap push (hotkey_module 24% ->).
#include <gtest/gtest.h>
#include "wingman/script/module_registry.hpp"
#include "wingman/event.hpp"
#include "wingman/hotkey.hpp"

#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef __linux__
#include <atomic>
#include <chrono>

#include "wingman/platform/input_factory.hpp"
#endif

using wingman::script::ModuleDescriptor;
using wingman::script::ScriptValue;
using wingman::EventHub;
using wingman::EventMessage;

namespace {

// Copy the module by value into a stable object (getAllModules() returns a temporary vector -- taking
// the address of an element dangles; only when the Linux heap happens not to reuse it do you read seemingly valid data; see the module glue
// getModule-by-value established discipline)
bool findModule(const char* name, ModuleDescriptor& out) {
    for (const auto& mod : wingman::script::modules::getAllModules()) {
        if (mod.name == name) {
            out = mod;
            return true;
        }
    }
    return false;
}

const ModuleDescriptor::FunctionEntry* findFunction(
    const ModuleDescriptor& mod, const char* name) {
    for (const auto& fn : mod.functions) {
        if (fn.name == name) return &fn;
    }
    return nullptr;
}

ScriptValue nullCallable(const std::vector<ScriptValue>&) {
    return ScriptValue::null();
}

#ifdef __linux__
template <typename Pred>
bool waitFor(Pred pred, int maxMs = 3000) {
    for (int waited = 0; waited < maxMs; waited += 25) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    return pred();
}
#endif

} // namespace

TEST(HotkeyModuleTest, RegisteredInRegistry) {
    ModuleDescriptor mod;
    ASSERT_TRUE(findModule("hotkey", mod));
    EXPECT_NE(findFunction(mod, "register"), nullptr);
    EXPECT_NE(findFunction(mod, "unregister"), nullptr);
}

TEST(HotkeyModuleTest, RegisterArgumentValidation) {
    ModuleDescriptor mod;
    ASSERT_TRUE(findModule("hotkey", mod));
    const auto* reg = findFunction(mod, "register");
    ASSERT_NE(reg, nullptr);

    // Empty args / combo not a string / callback not callable -> 0 (0 = registration failed)
    EXPECT_EQ((*reg)({}).asInt(), 0);
    EXPECT_EQ((*reg)({ScriptValue::fromInt(5), ScriptValue::fromCallable(nullCallable, true)}).asInt(), 0);
    EXPECT_EQ((*reg)({ScriptValue::fromString("Ctrl+P"), ScriptValue::fromInt(1)}).asInt(), 0);
}

TEST(HotkeyModuleTest, NonThreadSafeCallableRejected) {
    ModuleDescriptor mod;
    ASSERT_TRUE(findModule("hotkey", mod));
    const auto* reg = findFunction(mod, "register");
    ASSERT_NE(reg, nullptr);

    // After clearing, subscribe to the error event to verify gating rejects (callback fires from the background polling thread)
    wingman::HotkeyManager::defaultInstance().stop();
    std::string errorText;
    const uint64_t sub = EventHub::instance().subscribe("hotkey.error",
        [&](const EventMessage& msg) { errorText = msg.payload.value("error", ""); });
    ASSERT_NE(sub, 0u);

    ScriptValue badCallable = ScriptValue::fromCallable(
        [](const std::vector<ScriptValue>&) { return ScriptValue::null(); }, false);
    const ScriptValue result = (*reg)({ScriptValue::fromString("Ctrl+P"), badCallable});
    EXPECT_EQ(result.asInt(), 0);
    EXPECT_FALSE(errorText.empty()); // the gating error event already carries text

    EventHub::instance().unsubscribe(sub);
}

TEST(HotkeyModuleTest, RegisterUnregisterBookkeeping) {
    ModuleDescriptor mod;
    ASSERT_TRUE(findModule("hotkey", mod));
    const auto* reg = findFunction(mod, "register");
    const auto* unreg = findFunction(mod, "unregister");
    ASSERT_NE(reg, nullptr);
    ASSERT_NE(unreg, nullptr);

    wingman::HotkeyManager::defaultInstance().stop(); // clear state: bookkeeping counts from zero

    // Invalid combo text: manager parse failure returns 0, module passes it through unchanged
    EXPECT_EQ((*reg)({ScriptValue::fromString("Ctrl+ nonsense"), ScriptValue::fromCallable(nullCallable, true)}).asInt(), 0);

    // Valid combo: register succeeds -> unregister true -> duplicate unregister false
    const int64_t id = (*reg)({ScriptValue::fromString("Ctrl+F9"), ScriptValue::fromCallable(nullCallable, true)}).asInt();
    ASSERT_GT(id, 0);
    EXPECT_EQ(wingman::HotkeyManager::defaultInstance().count(), 1u);

    // unregister validation: missing arg / non-integer -> false
    EXPECT_EQ((*unreg)({}).asBool(), false);
    EXPECT_EQ((*unreg)({ScriptValue::fromString("x")}).asBool(), false);

    EXPECT_EQ((*unreg)({ScriptValue::fromInt(id)}).asBool(), true);
    EXPECT_EQ((*unreg)({ScriptValue::fromInt(id)}).asBool(), false);
    EXPECT_EQ(wingman::HotkeyManager::defaultInstance().count(), 0u);
    wingman::HotkeyManager::defaultInstance().stop();
}

#ifdef __linux__

// Callback body really fires: XTEST synthetic keys -> defaultInstance polling (30ms) -> rising edge
// trigger. A normal callback verifies the callback({}) path; an exception-throwing callback takes two beats through
// the std::exception and ... catches respectively.
TEST(HotkeyModuleTest, ComboPressFiresCallbackAndErrorPaths) {
    ModuleDescriptor mod;
    ASSERT_TRUE(findModule("hotkey", mod));
    const auto* reg = findFunction(mod, "register");
    const auto* unreg = findFunction(mod, "unregister");
    ASSERT_NE(reg, nullptr);
    ASSERT_NE(unreg, nullptr);

    auto input = wingman::platform::defaultSharedInput();
    if (!input || !input->initialize({})) {
        GTEST_SKIP() << "X display unavailable — combo firing needs a live X server";
    }

    wingman::HotkeyManager::defaultInstance().stop(); // clear state then re-register

    std::mutex mutex;
    int normalFires = 0;
    const ScriptValue normalCallable = ScriptValue::fromCallable(
        [&](const std::vector<ScriptValue>&) {
            std::lock_guard<std::mutex> lock(mutex);
            ++normalFires;
            return ScriptValue::null();
        }, true);

    // Exception-throwing callback: 1st trigger throws std::exception, 2nd throws a non-std object
    std::atomic<int> throwPhase{0};
    const ScriptValue throwingCallable = ScriptValue::fromCallable(
        [&](const std::vector<ScriptValue>&) {
            if (throwPhase.fetch_add(1) == 0) {
                throw std::runtime_error("hotkey probe");
            }
            throw 42;
            return ScriptValue::null(); // unreachable: return type must match CallableFunc
        }, true);

    const int64_t idNormal = (*reg)({ScriptValue::fromString("Ctrl+Alt+F9"), normalCallable}).asInt();
    const int64_t idThrow = (*reg)({ScriptValue::fromString("Ctrl+Alt+F10"), throwingCallable}).asInt();
    ASSERT_GT(idNormal, 0);
    ASSERT_GT(idThrow, 0);

    using wingman::platform::KeyCode;
    const auto pressCombo = [&](KeyCode key) {
        input->keyDown(KeyCode::Control);
        input->keyDown(KeyCode::Alt);
        input->keyDown(key);
    };
    const auto releaseCombo = [&](KeyCode key) {
        input->keyUp(key);
        input->keyUp(KeyCode::Alt);
        input->keyUp(KeyCode::Control);
    };

    // Ctrl+Alt+F9: normal callback trigger (relaxed budget: under high load the polling thread may not be first scheduled for seconds)
    pressCombo(KeyCode::F9);
    const bool fired = waitFor([&] {
        std::lock_guard<std::mutex> lock(mutex);
        return normalFires > 0;
    }, 15000);
    releaseCombo(KeyCode::F9);
    EXPECT_TRUE(fired) << "normal callback not fired via synthetic combo";

    // Ctrl+Alt+F10 two beats: fall into the two catches respectively (module swallows the exception, must not crash the test process)
    pressCombo(KeyCode::F10);
    EXPECT_TRUE(waitFor([&] { return throwPhase.load() >= 1; }, 10000));
    releaseCombo(KeyCode::F10);
    std::this_thread::sleep_for(std::chrono::milliseconds(60)); // leave time for fall-edge reset
    pressCombo(KeyCode::F10);
    EXPECT_TRUE(waitFor([&] { return throwPhase.load() >= 2; }, 10000));
    releaseCombo(KeyCode::F10);

    EXPECT_EQ((*unreg)({ScriptValue::fromInt(idNormal)}).asBool(), true);
    EXPECT_EQ((*unreg)({ScriptValue::fromInt(idThrow)}).asBool(), true);
    wingman::HotkeyManager::defaultInstance().stop();
    // Note: do NOT input->shutdown() -- shared input is a process-wide singleton; shutting it down makes
    // later cases that depend on its initialized state (MacroRecorder playback injection) silently no-op
}

#endif // __linux__
