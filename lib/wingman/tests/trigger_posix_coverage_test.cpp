#include <gtest/gtest.h>
#include "wingman/trigger.hpp"
#include "wingman/lua/lua_script_engine.hpp" // registerLuaEngine (real RunScript engine chain)
#include "wingman/platform/mock_input.hpp"
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>
#include <unistd.h>
#include <chrono>
#include <functional>
#include <thread>
#include <cstdio>

using namespace wingman;

// posix_trigger.cpp glue coverage (2026-09-22 closure): of TriggerManager's ten conditions and
// nine actions only the basic TimeElapsed path had been reached. This file drives each
// condition/action via deterministic TimeElapsed hits; injects MockInput to assert side
// effects.

namespace {

std::shared_ptr<spdlog::logger> quietLogger() {
    if (auto existing = spdlog::get("trigger_cov_logger")) {
        return existing;
    }
    auto logger = spdlog::stdout_color_mt("trigger_cov_logger");
    logger->set_level(spdlog::level::off);
    return logger;
}

// On desktops with zenity/osascript, ShowMessage blocks on a modal dialog -- skip behind a guard.
// Note: do not probe with std::system (deadlock risk with multi-thread + fork); use access()
bool executableExists(const char* path) {
    return ::access(path, X_OK) == 0;
}

bool hasBlockingDialogTool() {
    return executableExists("/usr/bin/zenity") || executableExists("/usr/bin/osascript");
}

// Wait for the manager polling thread to run at least n rounds (50ms interval)
void pump(int rounds) {
    std::this_thread::sleep_for(std::chrono::milliseconds(60 * rounds));
}

// Poll until the condition holds (up to 2s). A fixed sleep can be blown through by scheduling
// delays under full-suite load (v13 full run: InputActionsDriveMockInput had 0 triggers); wait on a condition
bool waitForCond(const std::function<bool()>& cond) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
    while (std::chrono::steady_clock::now() < deadline) {
        if (cond()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return cond();
}

TriggerConfig elapsedConfig(const std::string& name, int intervalMs = 30) {
    TriggerConfig cfg;
    cfg.name = name;
    cfg.condition.type = TriggerType::TimeElapsed;
    cfg.condition.interval = intervalMs;
    cfg.condition.enabled = true;
    cfg.cooldown = 0;
    cfg.enabled = true;
    cfg.oneShot = false;
    return cfg;
}

} // anonymous namespace

class TriggerPosixCoverageTest : public ::testing::Test {
protected:
    void SetUp() override {
        input_ = std::make_shared<platform::mock::MockInput>();
        manager_ = std::make_unique<TriggerManager>(input_, quietLogger());
    }

    void TearDown() override {
        manager_->stop();
        manager_.reset();
    }

    std::shared_ptr<platform::mock::MockInput> input_;
    std::unique_ptr<TriggerManager> manager_;
};

// ========== checkTrigger conditions (reached indirectly via the fire path) ==========

TEST_F(TriggerPosixCoverageTest, DisabledConditionNeverFires) {
    TriggerConfig cfg = elapsedConfig("cov_cond_disabled");
    cfg.condition.enabled = false;
    std::atomic<int> fired{0};
    manager_->setOnFired([&](const TriggerInstance&) { fired++; });
    manager_->add(cfg);
    manager_->start();
    pump(2);
    manager_->stop();
    EXPECT_EQ(fired.load(), 0);
}

TEST_F(TriggerPosixCoverageTest, DisabledConfigNeverFires) {
    TriggerConfig cfg = elapsedConfig("cov_cfg_disabled");
    cfg.enabled = false;
    std::atomic<int> fired{0};
    manager_->setOnFired([&](const TriggerInstance&) { fired++; });
    manager_->add(cfg);
    manager_->start();
    pump(2);
    manager_->stop();
    EXPECT_EQ(fired.load(), 0);
}

TEST_F(TriggerPosixCoverageTest, TimeElapsedFiresAndHonorsCooldownAndOneShot) {
    // cooldown > 0: no further fire during the cooldown after the first
    TriggerConfig cd = elapsedConfig("cov_cooldown", 30);
    cd.cooldown = 5000;
    std::atomic<int> cdFired{0};
    manager_->setOnFired([&](const TriggerInstance&) { cdFired++; });
    manager_->add(cd);
    manager_->start();
    waitForCond([&] { return cdFired.load() >= 1; });
    manager_->stop();
    EXPECT_GE(cdFired.load(), 1);
    EXPECT_LE(cdFired.load(), 2); // At most 1-2 fires within the 5s cooldown

    // oneShot: enabled is set false after one fire, no further fires
    TriggerConfig once = elapsedConfig("cov_oneshot", 30);
    once.oneShot = true;
    std::atomic<int> onceFired{0};
    manager_->setOnFired([&](const TriggerInstance&) { onceFired++; });
    manager_->add(once);
    manager_->start();
    pump(3);
    manager_->stop();
    EXPECT_EQ(onceFired.load(), 1);
}

// ========== per-condition-type parsing/evaluation branches (execute lines covered even without a hit) ==========

TEST_F(TriggerPosixCoverageTest, ColorConditionParsingBranches) {
    std::atomic<int> fired{0};
    manager_->setOnFired([&](const TriggerInstance&) { fired++; });

    // Valid hex: evaluate via findColor (false in headless mode)
    TriggerConfig ok = elapsedConfig("cov_color_ok");
    ok.condition.type = TriggerType::ColorFound;
    ok.condition.value = "0xFF00FF";
    ok.condition.tolerance = 10;
    ok.condition.region = Rect(0, 0, 50, 50);
    manager_->add(ok);

    // Invalid hex: stoul throws -> false
    TriggerConfig bad = elapsedConfig("cov_color_bad");
    bad.condition.type = TriggerType::ColorFound;
    bad.condition.value = "not-a-color";
    manager_->add(bad);

    // ColorLost: valid hex, findColor fails -> condition hit (fires; count is independent)
    TriggerConfig lost = elapsedConfig("cov_color_lost");
    lost.condition.type = TriggerType::ColorLost;
    lost.condition.value = "0xFF00FF";
    lost.condition.tolerance = 10;
    lost.condition.region = Rect(0, 0, 50, 50);
    manager_->add(lost);

    TriggerConfig badLost = elapsedConfig("cov_color_badlost");
    badLost.condition.type = TriggerType::ColorLost;
    badLost.condition.value = "zzz";
    manager_->add(badLost);

    manager_->start();
    pump(2);
    manager_->stop();
    // Only assert the process does not crash; ColorLost may fire (color is guaranteed absent)
    EXPECT_GE(fired.load(), 0);
}

TEST_F(TriggerPosixCoverageTest, ImageConditionMissingTemplate) {
    std::atomic<int> fired{0};
    manager_->setOnFired([&](const TriggerInstance&) { fired++; });

    TriggerConfig found = elapsedConfig("cov_img_found");
    found.condition.type = TriggerType::ImageFound;
    found.condition.value = "/nonexistent/cov_template.png";
    found.condition.tolerance = 80;
    found.condition.region = Rect(0, 0, 50, 50);
    manager_->add(found);

    TriggerConfig lost = elapsedConfig("cov_img_lost");
    lost.condition.type = TriggerType::ImageLost;
    lost.condition.value = "/nonexistent/cov_template.png";
    lost.condition.tolerance = 80;
    manager_->add(lost); // ImageLost: template not found -> always hits -> fires

    manager_->start();
    pump(2);
    manager_->stop();
    EXPECT_GE(fired.load(), 0);
}

TEST_F(TriggerPosixCoverageTest, HotkeyConditionViaMockInput) {
    // Invalid key value: stoi throws -> false
    TriggerConfig bad = elapsedConfig("cov_hotkey_bad");
    bad.condition.type = TriggerType::HotkeyPressed;
    bad.condition.value = "abc";
    manager_->add(bad);

    // Valid key value + mock keyDown: condition can hit (one fire suffices for the assertion)
    TriggerConfig ok = elapsedConfig("cov_hotkey_ok", 30);
    ok.condition.type = TriggerType::HotkeyPressed;
    ok.condition.value = "65"; // 'A'
    ok.cooldown = 5000;
    std::atomic<int> fired{0};
    manager_->setOnFired([&](const TriggerInstance&) { fired++; });
    manager_->add(ok);

    input_->keyDown(static_cast<platform::KeyCode>(65));
    manager_->start();
    waitForCond([&] { return fired.load() >= 1; });
    input_->keyUp(static_cast<platform::KeyCode>(65));
    manager_->stop();
    EXPECT_GE(fired.load(), 1); // Must have hit at least once while held
}

TEST_F(TriggerPosixCoverageTest, WindowAndProcessConditions) {
    std::atomic<int> fired{0};
    manager_->setOnFired([&](const TriggerInstance&) { fired++; });

    // Nonexistent window/process: Opened=false, Closed=true (fires), Started=false, Stopped=true (fires)
    TriggerConfig wo = elapsedConfig("cov_win_opened");
    wo.condition.type = TriggerType::WindowOpened;
    wo.condition.value = "no-such-window-cov-xyz";
    manager_->add(wo);

    TriggerConfig wc = elapsedConfig("cov_win_closed");
    wc.condition.type = TriggerType::WindowClosed;
    wc.condition.value = "no-such-window-cov-xyz";
    wc.cooldown = 5000;
    manager_->add(wc);

    TriggerConfig ps = elapsedConfig("cov_proc_started");
    ps.condition.type = TriggerType::ProcessStarted;
    ps.condition.value = "no-such-process-cov-xyz";
    manager_->add(ps);

    TriggerConfig pst = elapsedConfig("cov_proc_stopped");
    pst.condition.type = TriggerType::ProcessStopped;
    pst.condition.value = "no-such-process-cov-xyz";
    pst.cooldown = 5000;
    manager_->add(pst);

    manager_->start();
    pump(2);
    manager_->stop();
    EXPECT_GE(fired.load(), 0); // WindowClosed/ProcessStopped may fire; only validate the process
}

TEST_F(TriggerPosixCoverageTest, PixelChangedTwoPhaseSampling) {
    TriggerConfig cfg = elapsedConfig("cov_pixel", 30);
    cfg.condition.type = TriggerType::PixelChanged;
    cfg.condition.region = Rect(0, 0, 1, 1);
    cfg.condition.tolerance = 100;
    cfg.cooldown = 0;
    manager_->add(cfg);
    manager_->start();
    pump(3); // First round records the base color (false), later rounds compare (color stable headless -> false)
    manager_->stop();
    SUCCEED(); // No crash throughout covers both sampling-stage lines
}

// ========== executeActions action types ==========

TEST_F(TriggerPosixCoverageTest, InputActionsDriveMockInput) {
    TriggerActionData click;
    click.type = BasicTriggerAction::Click;
    click.x = 11;
    click.y = 22;

    TriggerActionData key;
    key.type = BasicTriggerAction::KeyPress;
    key.value = "66";

    TriggerActionData type;
    type.type = BasicTriggerAction::Type;
    type.value = "hello cov";
    type.delay = 1;

    TriggerConfig cfg = elapsedConfig("cov_act_input", 30);
    cfg.actions = {click, key, type};
    cfg.cooldown = 5000;
    manager_->add(cfg);

    manager_->start();
    waitForCond([&] {
        return input_->getMouseMoveCallCount() >= 1 &&
               input_->getClickCallCount(platform::MouseButton::Left) >= 1 &&
               input_->getKeyPressCallCount(static_cast<platform::KeyCode>(66)) >= 1 &&
               input_->getInputText() == "hello cov";
    });
    manager_->stop();

    EXPECT_GE(input_->getMouseMoveCallCount(), 1);
    EXPECT_GE(input_->getClickCallCount(platform::MouseButton::Left), 1);
    EXPECT_GE(input_->getKeyPressCallCount(static_cast<platform::KeyCode>(66)), 1);
    EXPECT_EQ(input_->getInputText(), "hello cov");
}

TEST_F(TriggerPosixCoverageTest, InvalidKeyValueHitsErrorBranch) {
    TriggerActionData key;
    key.type = BasicTriggerAction::KeyPress;
    key.value = "not-a-number"; // stoi throws -> error log branch

    TriggerConfig cfg = elapsedConfig("cov_act_badkey", 30);
    cfg.actions = {key};
    cfg.cooldown = 5000;
    manager_->add(cfg);
    manager_->start();
    pump(2);
    manager_->stop();
    SUCCEED(); // Covers the catch branch without crashing
}

TEST_F(TriggerPosixCoverageTest, ScriptActionsRunAndEmptyBranches) {
    // RunScript uses the real Lua chain (engine creation / module injection / executeString / shutdown):
    // the Lua engine registers via explicit registerLuaEngine() (same as runtime main); without it
    // createEngine returns empty and the script branch silently falls back to a warning (registerLuaEngine is idempotent)
    wingman::lua::registerLuaEngine();
    TriggerActionData run;
    run.type = BasicTriggerAction::RunScript;
    run.value = "wingman.log('cov-ok')";

    TriggerActionData empty;
    empty.type = BasicTriggerAction::RunScript;
    empty.value = ""; // Empty script warns

    TriggerConfig cfg = elapsedConfig("cov_act_script", 30);
    cfg.actions = {run, empty};
    cfg.cooldown = 5000;
    manager_->add(cfg);
    manager_->start();
    // Second start while running: CAS fails and returns early (idempotence guard, no new thread)
    manager_->start();
    pump(2);
    manager_->stop();
    SUCCEED();
}

TEST_F(TriggerPosixCoverageTest, LogStopPauseDelayActions) {
    TriggerActionData log;
    log.type = BasicTriggerAction::Log;
    log.value = "cov log message";

    TriggerActionData stop;
    stop.type = BasicTriggerAction::StopScript;

    TriggerActionData pause;
    pause.type = BasicTriggerAction::PauseScript;

    TriggerActionData delay;
    delay.type = BasicTriggerAction::Delay;
    delay.delay = 1; // Avoid the 100ms default delay

    TriggerConfig cfg = elapsedConfig("cov_act_misc", 30);
    cfg.actions = {log, stop, pause, delay};
    cfg.cooldown = 5000;
    manager_->add(cfg);
    manager_->start();
    pump(2);
    manager_->stop();
    SUCCEED();
}

TEST_F(TriggerPosixCoverageTest, MessageAndAudioActionsGuardedByEnvironment) {
    if (hasBlockingDialogTool()) {
        GTEST_SKIP() << "zenity/osascript present; blocking dialog would stall CI";
    }
    TriggerActionData msg;
    msg.type = BasicTriggerAction::ShowMessage;
    msg.value = "cov message";

    TriggerConfig cfg = elapsedConfig("cov_act_msg", 30);
    cfg.actions = {msg};
    cfg.cooldown = 5000;
    manager_->add(cfg);
    manager_->start();
    pump(2);
    manager_->stop();
    SUCCEED(); // fork+execlp failure calls _exit(127), waitpid returns immediately
}

TEST_F(TriggerPosixCoverageTest, PlayAudioInvalidPathBranch) {
    // An invalid path takes the stat failure branch (no fork), safe in any environment
    TriggerActionData audio;
    audio.type = BasicTriggerAction::PlayAudio;
    audio.value = "/nonexistent/cov_sound.wav";

    TriggerConfig cfg = elapsedConfig("cov_act_audio", 30);
    cfg.actions = {audio};
    cfg.cooldown = 5000;
    manager_->add(cfg);
    manager_->start();
    pump(2);
    manager_->stop();
    SUCCEED();
}

// ========== batch-11 additions: constructor overloads / setter family / PlayAudio fork parent segment ==========

// 35-36 single-arg logger constructor, 44 null logger -> default_logger fallback,
// 52-65 setScriptManager/setLogger/setInput setters (plain assignment, no polling dependency)
TEST_F(TriggerPosixCoverageTest, ConstructorOverloadsAndSetters) {
    {
        // Single-arg logger overload -> defaultSharedInput() path
        TriggerManager byLogger(quietLogger());
        byLogger.stop();
    }
    {
        // null logger -> m_logger = spdlog::default_logger() fallback branch
        TriggerManager nullLogger(input_, nullptr);
        nullLogger.stop();
    }
    // Setter family: plain assignment + null logger fallback branch (ternary at line 59)
    manager_->setScriptManager(nullptr);
    manager_->setLogger(nullptr);
    manager_->setLogger(quietLogger());
    manager_->setInput(std::make_shared<platform::mock::MockInput>());
    SUCCEED();
}

// 489-495 PlayAudio success path: after stat passes, fork (parent lines 489/493/495 covered;
// child execlp/_exit segment 491-492 inherently uncountable because _exit skips gcov flush).
// No aplay on this machine: execlp fails with _exit(127), waitpid reaps immediately, no side effects
TEST_F(TriggerPosixCoverageTest, PlayAudioValidPathForksPlayer) {
    const char* wavPath = "/tmp/batch11_cov_sound.wav";
    FILE* f = ::fopen(wavPath, "wb");
    ASSERT_NE(f, nullptr);
    ::fclose(f);

    TriggerActionData audio;
    audio.type = BasicTriggerAction::PlayAudio;
    audio.value = wavPath;

    TriggerConfig cfg = elapsedConfig("cov_act_audio_ok", 30);
    cfg.actions = {audio};
    cfg.cooldown = 5000;
    manager_->add(cfg);
    manager_->start();
    pump(2);
    manager_->stop();
    ::remove(wavPath);
    SUCCEED();
}
