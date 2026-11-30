#include <gtest/gtest.h>
#include "test_helpers.hpp" // statically initializes WINGMAN_CONFIG_DIR -> temp dir, avoiding real config pollution
#include "wingman/script_manager.hpp"
#include <atomic>
#include <chrono>
#include <fstream>
#include <mutex>
#include <thread>

#ifdef WINGMAN_HAS_LUA
#include "wingman/lua/lua_script_engine.hpp"
#endif

using namespace wingman;

// Gap-filling for script_manager.cpp real execution paths (2026-09-22, third
// coverage batch): script_manager_test.cpp only covers "script not found"
// defensive branches; runScriptInternal's engine creation, thread execution,
// timeout/error paths and event callback dispatch had zero coverage.
// This file takes temporary Lua script files through the full lifecycle.
// Implicit engine-registration contract: the Lua engine is registered into
// ScriptEngineFactory by registerLuaEngine() (called by runtime main), and the
// test process must register it too -- see tests/CMakeLists.txt for optional
// linking of wingman::lua. After the 2026-10-01 state-machine fix, the
// success legs of pause/resume and the running/paused states are reachable
// (runScriptInternal moves to running after the execution thread starts;
// previously the only assignment was in resumeScript -- a deadlock cycle).
// Still not testing callFunction's running path: under the synchronous model,
// during the running window the engine is owned by the execution thread, so a
// cross-thread call would be a data race (no production caller; see comments
// in script_manager.cpp and the todo entry).

namespace {

std::string writeScript(const std::string& name, const std::string& content) {
    std::string path = std::string(::testing::TempDir()) + name;
    std::ofstream f(path);
    f << content;
    return path;
}

class ScriptManagerExecTest : public ::testing::Test {
protected:
    void SetUp() override {
#ifdef WINGMAN_HAS_LUA
        // Idempotent (internal static registrar), equivalent to the call in runtime main
        wingman::lua::registerLuaEngine();
#endif
        mgr_.setOutputCallback([](const std::string&, const std::string&) {});
    }

    ScriptManager mgr_;
};

// ========== runScript full execution path ==========

TEST_F(ScriptManagerExecTest, RunSimpleScriptCompletes) {
    std::string path = writeScript("cov_ok.lua", "local x = 40\nreturn x + 2\n");
    ASSERT_TRUE(mgr_.loadScript("cov_ok", path));

    EXPECT_TRUE(mgr_.runScript("cov_ok"));

    auto info = mgr_.getScriptInfo("cov_ok");
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->state, ScriptState::completed);
    EXPECT_TRUE(info->lastError.empty());

    // Run again after completion: reuse the existing engine, do not rebuild
    EXPECT_TRUE(mgr_.runScript("cov_ok"));
}

TEST_F(ScriptManagerExecTest, RunScriptRoutesOutputAndEnv) {
    std::string path = writeScript("cov_env.lua", "print(GREETING)\nprint(\"second line\")\n");
    ScriptConfig config;
    config.env["GREETING"] = "hello-cov";
    ASSERT_TRUE(mgr_.loadScript("cov_env", path, config));

    std::mutex mu;
    std::string collected;
    mgr_.setOutputCallback([&](const std::string& scriptName, const std::string& output) {
        std::lock_guard lock(mu);
        EXPECT_EQ(scriptName, "cov_env");
        collected += output;
    });

    ASSERT_TRUE(mgr_.runScript("cov_env"));
    std::lock_guard lock(mu);
    // env vars are injected as strings via setGlobal; print routes to outputCallback
    EXPECT_NE(collected.find("hello-cov"), std::string::npos);
    EXPECT_NE(collected.find("second line"), std::string::npos);
}

TEST_F(ScriptManagerExecTest, RunScriptSyntaxErrorCapturesError) {
    std::string path = writeScript("cov_bad.lua", "this is not valid lua )(\n");
    ASSERT_TRUE(mgr_.loadScript("cov_bad", path));

    EXPECT_FALSE(mgr_.runScript("cov_bad"));

    auto info = mgr_.getScriptInfo("cov_bad");
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->state, ScriptState::error);
    EXPECT_FALSE(info->lastError.empty());
}

TEST_F(ScriptManagerExecTest, RunScriptTimeoutMarksErrorAndReturnsFalse) {
    // Finite loop (~seconds) + 100ms timeout -> timeout path reached and the
    // detached thread ends naturally; avoid `while true do end` (a detached
    // busy-wait thread would slow down the whole test suite)
    std::string path = writeScript("cov_slow.lua",
        "local n = 0\nfor i = 1, 500000000 do n = n + i end\nreturn n\n");
    ScriptConfig config;
    config.timeoutMs = 100;
    ASSERT_TRUE(mgr_.loadScript("cov_slow", path, config));

    EXPECT_FALSE(mgr_.runScript("cov_slow"));

    auto info = mgr_.getScriptInfo("cov_slow");
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->state, ScriptState::error);
    EXPECT_NE(info->lastError.find("timeout"), std::string::npos);
}

TEST_F(ScriptManagerExecTest, EventCallbackFiresOnRunResults) {
    std::string okPath = writeScript("cov_ev_ok.lua", "return 1\n");
    std::string badPath = writeScript("cov_ev_bad.lua", ")(\n");
    ASSERT_TRUE(mgr_.loadScript("cov_ev_ok", okPath));
    ASSERT_TRUE(mgr_.loadScript("cov_ev_bad", badPath));

    std::mutex mu;
    std::vector<std::pair<std::string, ScriptEvent>> events;
    mgr_.setEventCallback([&](const std::string& name, ScriptEvent event, const std::string&) {
        std::lock_guard lock(mu);
        events.emplace_back(name, event);
    });

    ASSERT_TRUE(mgr_.runScript("cov_ev_ok"));
    ASSERT_FALSE(mgr_.runScript("cov_ev_bad"));

    std::lock_guard lock(mu);
    bool sawStarted = false, sawError = false;
    for (auto& [name, ev] : events) {
        if (name == "cov_ev_ok" && ev == ScriptEvent::started) sawStarted = true;
        if (name == "cov_ev_bad" && ev == ScriptEvent::error) sawError = true;
    }
    EXPECT_TRUE(sawStarted);
    EXPECT_TRUE(sawError);
}

// ========== reload and lifecycle ==========

TEST_F(ScriptManagerExecTest, ReloadScriptResetsStateAndReruns) {
    std::string path = writeScript("cov_reload.lua", "return 7\n");
    ASSERT_TRUE(mgr_.loadScript("cov_reload", path));
    ASSERT_TRUE(mgr_.runScript("cov_reload"));

    EXPECT_TRUE(mgr_.reloadScript("cov_reload"));
    EXPECT_TRUE(mgr_.runScript("cov_reload"));

    auto info = mgr_.getScriptInfo("cov_reload");
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->state, ScriptState::completed);

    EXPECT_TRUE(mgr_.unloadScript("cov_reload"));
    EXPECT_FALSE(mgr_.runScript("cov_reload")); // running an unloaded script is rejected
}

// ========== full state-machine chain (regression pin for 2026-10-01 deadlock fix) ==========

namespace {

// Poll until the script reaches the expected state (the wait loop settles in 50ms cycles; timeout is just the failure cap)
bool waitForState(ScriptManager& mgr, const std::string& name, ScriptState expected,
                  int timeoutMs = 5000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        auto info = mgr.getScriptInfo(name);
        if (info && info->state == expected) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

} // namespace

// ========== execution stats (261 performance stats: per-script in-process counters) ==========

TEST_F(ScriptManagerExecTest, StatsAccumulateAcrossRuns) {
    std::string path = writeScript("cov_stat_ok.lua", "return 1\n");
    ASSERT_TRUE(mgr_.loadScript("cov_stat_ok", path));

    ASSERT_TRUE(mgr_.runScript("cov_stat_ok"));
    ASSERT_TRUE(mgr_.runScript("cov_stat_ok"));

    auto info = mgr_.getScriptInfo("cov_stat_ok");
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->stats.runCount, 2u);
    EXPECT_EQ(info->stats.successCount, 2u);
    EXPECT_EQ(info->stats.failCount, 0u);
    EXPECT_GE(info->stats.lastRunAt, 1u);  // start time recorded as epoch ms
    // cumulative duration on success >= most recent duration
    EXPECT_GE(info->stats.totalDurationMs, info->stats.lastDurationMs);
}

TEST_F(ScriptManagerExecTest, StatsCountFailuresNotStops) {
    std::string badPath = writeScript("cov_stat_bad.lua", ")(\n");
    ASSERT_TRUE(mgr_.loadScript("cov_stat_bad", badPath));
    EXPECT_FALSE(mgr_.runScript("cov_stat_bad"));

    auto info = mgr_.getScriptInfo("cov_stat_bad");
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->stats.runCount, 1u);
    EXPECT_EQ(info->stats.successCount, 0u);
    EXPECT_EQ(info->stats.failCount, 1u);

    // User-initiated stop: counts in runCount but not success/fail (long script
    // stopped while running; a sleep-loop script lets the detached thread end
    // naturally after stop without burning CPU)
    std::string slowPath = writeScript("cov_stat_stop.lua",
        "for i = 1, 40 do wingman.timer.sleep(25) end\n");
    ScriptConfig config;
    config.timeoutMs = 10000;
    ASSERT_TRUE(mgr_.loadScript("cov_stat_stop", slowPath, config));
    std::atomic<bool> stopRunResult{true};
    std::thread runner([&] { stopRunResult = mgr_.runScript("cov_stat_stop"); });
    ASSERT_TRUE(waitForState(mgr_, "cov_stat_stop", ScriptState::running));
    EXPECT_TRUE(mgr_.stopScript("cov_stat_stop"));
    runner.join();
    EXPECT_FALSE(stopRunResult.load());

    auto stopInfo = mgr_.getScriptInfo("cov_stat_stop");
    ASSERT_NE(stopInfo, nullptr);
    EXPECT_EQ(stopInfo->stats.runCount, 1u);
    EXPECT_EQ(stopInfo->stats.successCount, 0u);
    EXPECT_EQ(stopInfo->stats.failCount, 0u);
}

// wingman.timer.sleep works on all platforms (the wingman global table is not
// affected by sandbox stripping), keeping the script alive long enough to
// observe/manipulate intermediate states; after stop, the execution thread
// sleeps off the remaining time and exits naturally without burning CPU.
TEST_F(ScriptManagerExecTest, PauseResumeStopFullChainIsReachable) {
    // Regression pin for the structural defect logged 2026-09-29: running was
    // unreachable (the only assignment was in resumeScript, resume requires
    // paused, pause requires running -- a deadlock cycle), so the full chain
    // start->running->pause->paused->resume->running->stop was unreachable.
    // Fix: move to running after the execution thread starts; stop is now
    // cooperative (stopRequested, no longer shutting down the engine the
    // execution thread is using), final state loaded.
    std::string path = writeScript("cov_chain.lua",
        "for i = 1, 150 do wingman.timer.sleep(20) end\n");
    ASSERT_TRUE(mgr_.loadScript("cov_chain", path));

    std::atomic<bool> runResult{true};
    std::thread runner([&] { runResult = mgr_.runScript("cov_chain"); });

    ASSERT_TRUE(waitForState(mgr_, "cov_chain", ScriptState::running));
    EXPECT_EQ(mgr_.getRunningScripts(), std::vector<std::string>({"cov_chain"}));

    // Reentrancy guard: another run while running is rejected (the old
    // implementation stopped then restarted, concurrently reusing the same
    // engine as the execution thread)
    EXPECT_FALSE(mgr_.runScript("cov_chain"));
    EXPECT_NE(mgr_.getScriptInfo("cov_chain")->lastError.find("already running"),
              std::string::npos);

    // pause: running -> paused (bookkeeping state; underlying execution continues)
    EXPECT_TRUE(mgr_.pauseScript("cov_chain"));
    EXPECT_EQ(mgr_.getScriptInfo("cov_chain")->state, ScriptState::paused);
    EXPECT_TRUE(mgr_.getRunningScripts().empty());
    EXPECT_FALSE(mgr_.pauseScript("cov_chain")); // duplicate pause rejected
    // callFunction requires running: rejected outright while paused (engine untouched)
    EXPECT_FALSE(mgr_.callFunction("cov_chain", "nosuch"));

    // resume: paused -> running
    EXPECT_TRUE(mgr_.resumeScript("cov_chain"));
    EXPECT_EQ(mgr_.getScriptInfo("cov_chain")->state, ScriptState::running);
    EXPECT_FALSE(mgr_.resumeScript("cov_chain")); // duplicate resume rejected

    // stop: running -> stopping (wait loop settles within <=50ms) -> loaded
    EXPECT_TRUE(mgr_.stopScript("cov_chain"));
    const auto midState = mgr_.getScriptInfo("cov_chain")->state;
    EXPECT_TRUE(midState == ScriptState::stopping || midState == ScriptState::loaded);
    ASSERT_TRUE(waitForState(mgr_, "cov_chain", ScriptState::loaded, 2000));

    runner.join();
    EXPECT_FALSE(runResult.load()); // a stopped run does not report success

    const auto info = mgr_.getScriptInfo("cov_chain");
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->state, ScriptState::loaded); // stop terminal state: distinct from completed/error
    EXPECT_TRUE(info->lastError.empty());        // stopping is not an error
    EXPECT_EQ(info->engine, nullptr);            // manager-side engine reference released
}

TEST_F(ScriptManagerExecTest, RerunAfterStopCreatesFreshRun) {
    std::string path = writeScript("cov_rerun.lua",
        "for i = 1, 40 do wingman.timer.sleep(25) end\n");
    ASSERT_TRUE(mgr_.loadScript("cov_rerun", path));

    std::atomic<bool> firstRun{true};
    std::thread runner([&] { firstRun = mgr_.runScript("cov_rerun"); });
    ASSERT_TRUE(waitForState(mgr_, "cov_rerun", ScriptState::running));
    EXPECT_TRUE(mgr_.stopScript("cov_rerun"));
    ASSERT_TRUE(waitForState(mgr_, "cov_rerun", ScriptState::loaded, 2000));
    runner.join();
    EXPECT_FALSE(firstRun.load());

    // Rerun after stop settles: loaded is not in the reentrancy guard set; the
    // old engine is held by the detached thread, so the new run creates a fresh
    // engine and executes fully to completed
    EXPECT_TRUE(mgr_.runScript("cov_rerun"));
    EXPECT_EQ(mgr_.getScriptInfo("cov_rerun")->state, ScriptState::completed);
}

// A user-initiated stop reaches stopScript's stopped event callback leg
// (naturally finished runs only emit started/completed/error; stopped is only
// emitted on cooperative stop)
TEST_F(ScriptManagerExecTest, StopScriptFiresStoppedEventCallback) {
    std::string path = writeScript("cov_ev_stop.lua",
        "for i = 1, 40 do wingman.timer.sleep(25) end\n");
    ASSERT_TRUE(mgr_.loadScript("cov_ev_stop", path));

    std::mutex mu;
    std::vector<std::pair<std::string, ScriptEvent>> events;
    mgr_.setEventCallback([&](const std::string& name, ScriptEvent event, const std::string&) {
        std::lock_guard lock(mu);
        events.emplace_back(name, event);
    });

    std::atomic<bool> runResult{true};
    std::thread runner([&] { runResult = mgr_.runScript("cov_ev_stop"); });
    ASSERT_TRUE(waitForState(mgr_, "cov_ev_stop", ScriptState::running));
    EXPECT_TRUE(mgr_.stopScript("cov_ev_stop"));
    ASSERT_TRUE(waitForState(mgr_, "cov_ev_stop", ScriptState::loaded, 2000));
    runner.join();
    EXPECT_FALSE(runResult.load());

    std::lock_guard lock(mu);
    // A stopped run emits no started event (runScript only sends started when
    // result==true, see the runScript wrapper); the stopped event comes from
    // stopScript itself
    bool sawStarted = false, sawStopped = false;
    for (auto& [name, ev] : events) {
        if (name == "cov_ev_stop" && ev == ScriptEvent::started) sawStarted = true;
        if (name == "cov_ev_stop" && ev == ScriptEvent::stopped) sawStopped = true;
    }
    EXPECT_FALSE(sawStarted);
    EXPECT_TRUE(sawStopped);
}

// Unloading while running: unloadScript first settles via stopScript_Locked
// then erases the registry entry; the detached execution thread detects the
// stale handle and settles (returns false), no dangling state or crash
TEST_F(ScriptManagerExecTest, UnloadRunningScriptStopsAndRemoves) {
    std::string path = writeScript("cov_unload_run.lua",
        "for i = 1, 40 do wingman.timer.sleep(25) end\n");
    ASSERT_TRUE(mgr_.loadScript("cov_unload_run", path));

    std::atomic<bool> runResult{true};
    std::thread runner([&] { runResult = mgr_.runScript("cov_unload_run"); });
    ASSERT_TRUE(waitForState(mgr_, "cov_unload_run", ScriptState::running));

    EXPECT_TRUE(mgr_.unloadScript("cov_unload_run"));
    EXPECT_FALSE(mgr_.hasScript("cov_unload_run"));

    runner.join();
    EXPECT_FALSE(runResult.load());
}

} // anonymous namespace
