// StandaloneMode (standalone_mode.cpp) coverage-gap tests.
// Baseline: 78% (51 lines uncovered) - coverage came almost entirely from indirect
// drives in agent_loopback_test; this file directly tests the single-machine-mode orchestration surface: start
// idempotency / directory creation failure, autoStart wiring (including empty-string
// output callback skip), script registration and state mapping (loaded/error/completed
// current-state pins), unknown-id defense, pause/resume/stopAll count contracts for idle scripts,
// stop/unload fallback legs after the manager-side entry is gone, getConfig.
//
// After the 2026-10-01 ScriptManager state-machine fix, full-chain regression pins were added: running was
// previously unreachable (the only assignment site is resumeScript, resume requires paused, pause requires
// running - a deadlock cycle), so pause/resume success legs, non-zero bulk counts, running/paused state mappings
// and their state_changed pushes were all unreachable; the stop-success leg was only reachable via concurrent stop
// during the starting window, with an accompanying data race between engine->shutdown() and the execution
// thread (never triggered). After the fix: the execution thread moves to running on start, and stop is
// cooperative (stopRequested, terminal state loaded) - the full chain and bulk count increments are pinned
// here by the FullChain/Bulk cases (root cause and fix see the CHANGELOG entry this round).
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "wingman/agentcore/event_buffer.hpp"
#include "wingman/lua/lua_script_engine.hpp"
#include "wingman/runtime/runtime_context.hpp"
#include "wingman/runtime/standalone_mode.hpp"
#include "wingman/script_manager.hpp"

namespace fs = std::filesystem;

using wingman::runtime::EventBuffer;
using wingman::runtime::getScriptManager;
using wingman::runtime::ScriptState;
using wingman::runtime::StandaloneMode;
using wingman::runtime::StandaloneModeConfig;

namespace {

// Each case gets its own temp directory; EventBuffer is a process-level singleton - drain before actions to clear
// residue, then drain after to assert (filter this case's events by method + payload.id).
class StandaloneModeCoverageTest : public ::testing::Test {
protected:
    void SetUp() override {
        // Lua engine lazily registered via registerLuaEngine() (static registrar inside the function),
        // same wiring as rpc_ipc_test; idempotent, repeated calls have no side effects
        wingman::lua::registerLuaEngine();
        static std::atomic<uint64_t> seq{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir_ = fs::temp_directory_path() /
               ("wm_standalone_" + std::to_string(stamp) + "_" +
                std::to_string(seq.fetch_add(1)));
        fs::create_directories(dir_);
        EventBuffer::instance().drain();
    }

    void TearDown() override {
        std::error_code ec;
        fs::remove_all(dir_, ec);
    }

    fs::path writeScript(const std::string& name, const std::string& content) {
        const auto path = dir_ / name;
        std::ofstream f(path);
        f << content;
        return path;
    }

    static std::vector<nlohmann::json> drainedEvents(const std::string& method,
                                                      const std::string& scriptId) {
        std::vector<nlohmann::json> found;
        for (const auto& evt : EventBuffer::instance().drain()) {
            if (evt.method != method) continue;
            if (scriptId.empty() || evt.payload.value("id", "") == scriptId) {
                found.push_back(evt.payload);
            }
        }
        return found;
    }

    // Poll until the script reaches the expected runtime state (the manager wait loop wraps up on a 50ms
    // period; the timeout upper bound is only a failure deadline)
    static bool waitForRuntimeState(const StandaloneMode& mode, const std::string& id,
                                    ScriptState expected, int timeoutMs = 5000) {
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline) {
            if (mode.getScript(id).state == expected) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    }

    fs::path dir_;
};

} // namespace

// ========== start(): idempotency / directory creation failure / autoStart wiring ==========

TEST_F(StandaloneModeCoverageTest, StartTwiceReturnsTrue) {
    StandaloneModeConfig config;
    config.scriptDir = dir_.string();
    StandaloneMode mode(config);
    ASSERT_TRUE(mode.start());
    EXPECT_TRUE(mode.start());  // already running: idempotent true after a warning
    mode.stop();
}

TEST_F(StandaloneModeCoverageTest, StartFailsWhenScriptDirOccupiedByRegularFile) {
    const auto blocker = dir_ / "blocker";
    { std::ofstream f(blocker); }
    StandaloneModeConfig config;
    config.scriptDir = blocker.string();  // path occupied by a regular file -> create_directories throws
    StandaloneMode mode(config);
    EXPECT_FALSE(mode.start());
}

TEST_F(StandaloneModeCoverageTest, AutoStartLoadsAndRunsQuickScript) {
    // Empty print() sends an empty string via the engine output callback (pinned in lua_script_engine_test),
    // so StandaloneMode's output callback must skip empty strings and forward only non-empty output.
    const auto script = writeScript("quick.lua",
                                    "print('hello standalone')\nprint()\n");
    StandaloneModeConfig config;
    config.scriptDir = dir_.string();
    config.autoStart = {script.string()};
    StandaloneMode mode(config);
    ASSERT_TRUE(mode.start());

    const auto scripts = mode.listScripts();
    ASSERT_EQ(scripts.size(), 1u);
    const auto& info = scripts[0];
    EXPECT_NE(info.id.find("script_"), std::string::npos);
    EXPECT_EQ(info.path, script.string());

    const auto outputs = drainedEvents("script.output", info.id);
    ASSERT_EQ(outputs.size(), 1u) << "empty output must be skipped, exactly one non-empty output";
    EXPECT_EQ(outputs[0].value("output", ""), "hello standalone");

    // startScript blocks until the script completes: completed has no toRuntimeState mapping ->
    // current-state pin Unknown (arguably should be Stopped, logged as an observation item, not changed)
    EXPECT_EQ(mode.getScript(info.id).state, ScriptState::Unknown);
    mode.stop();
}

TEST_F(StandaloneModeCoverageTest, AutoStartSkipsMissingScript) {
    StandaloneModeConfig config;
    config.scriptDir = dir_.string();
    config.autoStart = {(dir_ / "missing.lua").string()};
    StandaloneMode mode(config);
    ASSERT_TRUE(mode.start());
    EXPECT_TRUE(mode.listScripts().empty());
    mode.stop();
}

// ========== loadScript / unloadScript / startScript ==========

TEST_F(StandaloneModeCoverageTest, LoadScriptReportsStoppedUntilReload) {
    // Current-state pin: manager.loadScript registers the entry but does not set the loaded state (ScriptInfo defaults
    // to unloaded) -> maps to Stopped; the loaded state appears only after reloadScript
    const auto script = writeScript("idle.lua", "x = 1\n");
    StandaloneModeConfig config;
    config.scriptDir = dir_.string();
    StandaloneMode mode(config);
    const auto id = mode.loadScript(script.string());
    ASSERT_FALSE(id.empty());

    auto info = mode.getScript(id);
    EXPECT_EQ(info.id, id);
    EXPECT_EQ(info.path, script.string());
    EXPECT_EQ(info.state, ScriptState::Stopped);  // unloaded -> Stopped (current-state pin)
    EXPECT_TRUE(info.error.empty());

    ASSERT_TRUE(getScriptManager().reloadScript(id));  // reload sets loaded
    info = mode.getScript(id);
    EXPECT_EQ(info.state, ScriptState::Loaded);  // loaded → Loaded
    mode.stop();
}

TEST_F(StandaloneModeCoverageTest, FailedScriptReportsErrorStateAndEvent) {
    const auto script = writeScript("boom.lua", "error('boom-stmt')\n");
    StandaloneModeConfig config;
    config.scriptDir = dir_.string();
    StandaloneMode mode(config);
    ASSERT_TRUE(mode.start());  // registers the error event callback (the GUI perceives failure states)
    const auto id = mode.loadScript(script.string());
    ASSERT_FALSE(id.empty());

    EXPECT_FALSE(mode.startScript(id));  // execution failed: started=false, no running push
    const auto info = mode.getScript(id);
    EXPECT_EQ(info.state, ScriptState::Error);
    EXPECT_NE(info.error.find("boom-stmt"), std::string::npos);

    // Script-level errors are pushed through the callback registered via start() (the GUI perceives failure states)
    const auto events = drainedEvents("script.state_changed", id);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].value("state", ""), "error");
    EXPECT_NE(events[0].value("error", "").find("boom-stmt"), std::string::npos);
    mode.stop();
}

TEST_F(StandaloneModeCoverageTest, StartScriptUnknownIdReturnsFalse) {
    StandaloneModeConfig config;
    config.scriptDir = dir_.string();
    StandaloneMode mode(config);
    EXPECT_FALSE(mode.startScript("no-such-script"));
}

TEST_F(StandaloneModeCoverageTest, UnloadScriptFailsWhenManagerEntryAlreadyGone) {
    // The registration map can drift out of sync with the process-level ScriptManager (directly unload the manager entry here
    // to simulate it): stopScript/unloadScript both miss -> return false
    const auto script = writeScript("gone.lua", "x = 1\n");
    StandaloneModeConfig config;
    config.scriptDir = dir_.string();
    StandaloneMode mode(config);
    const auto id = mode.loadScript(script.string());
    ASSERT_FALSE(id.empty());
    ASSERT_TRUE(getScriptManager().unloadScript(id));

    // The registration map hits but the manager entry is already gone: getScript falls back to the default ScriptInfo
    EXPECT_EQ(mode.getScript(id).state, ScriptState::Unknown);

    EXPECT_FALSE(mode.unloadScript(id));
}

// ========== bulk operations on idle scripts: count contract 0 ==========

TEST_F(StandaloneModeCoverageTest, BulkOperationsCountZeroForIdleScripts) {
    StandaloneModeConfig config;
    config.scriptDir = dir_.string();
    StandaloneMode mode(config);
    ASSERT_FALSE(mode.loadScript(writeScript("a.lua", "x = 1\n").string()).empty());
    ASSERT_FALSE(mode.loadScript(writeScript("b.lua", "x = 2\n").string()).empty());
    ASSERT_EQ(mode.listScripts().size(), 2u);

    // Idle (loaded) scripts fail pause/resume/stop -> count 0 (for the counterpart case, see
    // BulkOperationsCountRunningScripts for bulk count increments on running scripts)
    EXPECT_EQ(mode.pauseAllScripts(), 0u);
    EXPECT_EQ(mode.resumeAllScripts(), 0u);
    EXPECT_EQ(mode.stopAllScripts(), 0u);
    mode.stop();
}

// ========== state machine full chain (2026-10-01 deadlock-cycle fix regression pin) ===========

TEST_F(StandaloneModeCoverageTest, FullChainRunningPauseResumeStopReachable) {
    // The full chain start->running->pause->paused->resume->running->stop was previously unreachable
    // (running was never assigned - deadlock cycle, see the header note); after the fix it is driven state by state
    // through StandaloneMode's orchestration surface, pinning the running/paused state mappings (toRuntimeState)
    // and their state_changed pushes too. The script stays resident via wingman.timer.sleep (the wingman global table
    // is available under the sandbox); after being stopped, the execution thread sleeps out its remaining time and
    // exits on its own.
    const auto script = writeScript("chain.lua",
                                    "for i = 1, 150 do wingman.timer.sleep(20) end\n");
    StandaloneModeConfig config;
    config.scriptDir = dir_.string();
    StandaloneMode mode(config);
    ASSERT_TRUE(mode.start());  // registers the manager error event callback
    const auto id = mode.loadScript(script.string());
    ASSERT_FALSE(id.empty());

    std::atomic<bool> runResult{true};
    std::thread runner([&] { runResult = mode.startScript(id); });

    ASSERT_TRUE(waitForRuntimeState(mode, id, ScriptState::Running));
    EXPECT_TRUE(mode.pauseScript(id));
    EXPECT_EQ(mode.getScript(id).state, ScriptState::Paused);
    EXPECT_TRUE(mode.resumeScript(id));
    EXPECT_EQ(mode.getScript(id).state, ScriptState::Running);
    EXPECT_TRUE(mode.stopScript(id));
    ASSERT_TRUE(waitForRuntimeState(mode, id, ScriptState::Loaded, 2000));

    runner.join();
    EXPECT_FALSE(runResult.load());  // a stopped run reports no success (and no running push)

    // Event sequence: paused -> running(resume) -> stopped; startScript returns false and pushes no running
    // because it was stopped
    const auto events = drainedEvents("script.state_changed", id);
    ASSERT_EQ(events.size(), 3u);
    EXPECT_EQ(events[0].value("state", ""), "paused");
    EXPECT_EQ(events[1].value("state", ""), "running");
    EXPECT_EQ(events[2].value("state", ""), "stopped");
    mode.stop();
}

TEST_F(StandaloneModeCoverageTest, BulkOperationsCountRunningScripts) {
    // Bulk count increment regression pin: previously pauseAll/resumeAll/stopAll non-zero counts were
    // unreachable (running was unreachable), so every script always had an idle count of 0.
    StandaloneModeConfig config;
    config.scriptDir = dir_.string();
    StandaloneMode mode(config);
    const auto idA = mode.loadScript(
        writeScript("long_a.lua", "for i = 1, 100 do wingman.timer.sleep(20) end\n").string());
    const auto idB = mode.loadScript(
        writeScript("long_b.lua", "for i = 1, 100 do wingman.timer.sleep(20) end\n").string());
    ASSERT_FALSE(idA.empty());
    ASSERT_FALSE(idB.empty());

    std::atomic<bool> runA{true}, runB{true};
    std::thread runnerA([&] { runA = mode.startScript(idA); });
    std::thread runnerB([&] { runB = mode.startScript(idB); });

    ASSERT_TRUE(waitForRuntimeState(mode, idA, ScriptState::Running));
    ASSERT_TRUE(waitForRuntimeState(mode, idB, ScriptState::Running));

    EXPECT_EQ(mode.pauseAllScripts(), 2u);
    EXPECT_EQ(mode.getScript(idA).state, ScriptState::Paused);
    EXPECT_EQ(mode.getScript(idB).state, ScriptState::Paused);

    EXPECT_EQ(mode.resumeAllScripts(), 2u);
    EXPECT_EQ(mode.getScript(idA).state, ScriptState::Running);
    EXPECT_EQ(mode.getScript(idB).state, ScriptState::Running);

    EXPECT_EQ(mode.stopAllScripts(), 2u);
    ASSERT_TRUE(waitForRuntimeState(mode, idA, ScriptState::Loaded, 2000));
    ASSERT_TRUE(waitForRuntimeState(mode, idB, ScriptState::Loaded, 2000));

    runnerA.join();
    runnerB.join();
    EXPECT_FALSE(runA.load());
    EXPECT_FALSE(runB.load());
    mode.stop();
}

// ========== stop(): cleanup fallback legs ==========

TEST_F(StandaloneModeCoverageTest, StopToleratesScriptVanishedFromManager) {
    const auto script = writeScript("vanish.lua", "x = 1\n");
    StandaloneModeConfig config;
    config.scriptDir = dir_.string();
    StandaloneMode mode(config);
    const auto id = mode.loadScript(script.string());
    ASSERT_FALSE(id.empty());
    ASSERT_TRUE(getScriptManager().unloadScript(id));

    mode.stop();  // dual failure of stopScript/unloadScript only logs, no throw or crash
    EXPECT_TRUE(mode.listScripts().empty());
}

// ========== query defense / config mirror ==========

TEST_F(StandaloneModeCoverageTest, GetScriptUnknownIdReturnsDefaultInfo) {
    StandaloneModeConfig config;
    config.scriptDir = dir_.string();
    StandaloneMode mode(config);
    const auto info = mode.getScript("never-loaded");
    EXPECT_TRUE(info.id.empty());
    EXPECT_TRUE(info.path.empty());
    EXPECT_EQ(info.state, ScriptState::Unknown);
}

TEST_F(StandaloneModeCoverageTest, GetConfigMirrorsConstructionConfig) {
    StandaloneModeConfig config;
    config.scriptDir = dir_.string();
    config.autoStart = {"/tmp/a.lua", "/tmp/b.lua"};
    StandaloneMode mode(config);
    const auto& mirrored = mode.getConfig();
    EXPECT_EQ(mirrored.scriptDir, dir_.string());
    ASSERT_EQ(mirrored.autoStart.size(), 2u);
    EXPECT_EQ(mirrored.autoStart[0], "/tmp/a.lua");
    EXPECT_EQ(mirrored.autoStart[1], "/tmp/b.lua");
}
