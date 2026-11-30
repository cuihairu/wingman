#include "wingman/androidagent/script_runner.hpp"

#include "wingman/androidagent/android_script_api.hpp"

#include <sol/sol.hpp>

#include <algorithm>
#include <chrono>
#include <sstream>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

namespace wingman::android {

namespace {

// The stop flag pointer is passed to the instruction hook via LUA_REGISTRYINDEX
// (light userdata). Taking its address guarantees a unique key; the pointer
// stays valid for the lifetime of runSync.
char kStopFlagKey = 0;

// Instruction-count hook: runs inside the script thread (the only safe
// interruption method under the lua_State single-thread constraint); once the
// stop flag is set it forces a luaL_error to break execution.
void stopHookThunk(lua_State* L, lua_Debug* /*ar*/) {
    lua_rawgetp(L, LUA_REGISTRYINDEX, &kStopFlagKey);
    auto* stopFlag = static_cast<std::atomic<bool>*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    if (stopFlag && stopFlag->load(std::memory_order_relaxed)) {
        luaL_error(L, "script stopped");
    }
}

constexpr int kHookInstructionCount = 100000;  // Check granularity for the infinite-loop backstop

// print/log implementation: each argument goes through Lua tostring
// (number/table/__tostring all supported), joined with tab per the standard
// print semantics. Also interrupts when the stop flag is set (print-loop
// scenario).
void luaPrint(sol::state& lua, std::atomic<bool>& stopFlag,
              const ScriptRunner::OutputCallback& output, sol::variadic_args va) {
    std::ostringstream oss;
    bool first = true;
    for (auto item : va) {
        if (!first) {
            oss << '\t';
        }
        first = false;
        oss << lua["tostring"](item).get<std::string>();
    }
    output(oss.str());
    if (stopFlag.load(std::memory_order_relaxed)) {
        throw sol::error("script stopped");
    }
}

// wingman.sleep: sleeps in slices (50ms each); throws to interrupt as soon
// as stop is requested
void wingmanSleep(std::atomic<bool>& stopFlag, double milliseconds) {
    if (milliseconds < 0) {
        milliseconds = 0;
    }
    constexpr double kSliceMs = 50.0;
    double waited = 0;
    while (waited < milliseconds && !stopFlag.load(std::memory_order_relaxed)) {
        const double step = std::min(kSliceMs, milliseconds - waited);
        std::this_thread::sleep_for(
            std::chrono::milliseconds(static_cast<long long>(step)));
        waited += step;
    }
    if (stopFlag.load(std::memory_order_relaxed)) {
        throw sol::error("script stopped");
    }
}

} // namespace

ScriptRunner::~ScriptRunner() {
    stop();
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool ScriptRunner::start(const std::string& executionId, const std::string& content,
                         const std::string& language) {
    if (language != "lua" && !language.empty()) {
        return false;
    }
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return false;  // A script is already running
    }
    // The previous thread must have exited since running_ was set to false; safe to reclaim
    if (worker_.joinable()) {
        worker_.join();
    }
    {
        std::lock_guard<std::mutex> lock(executionMutex_);
        executionId_ = executionId;
    }
    stopFlag_.store(false, std::memory_order_relaxed);
    worker_ = std::thread(&ScriptRunner::threadMain, this,
                          executionId, content, language);
    return true;
}

void ScriptRunner::stop() {
    stopFlag_.store(true, std::memory_order_relaxed);
}

std::string ScriptRunner::executionId() const {
    std::lock_guard<std::mutex> lock(executionMutex_);
    return executionId_;
}

void ScriptRunner::setOutputCallback(OutputCallback callback) {
    std::lock_guard<std::mutex> lock(outputMutex_);
    output_ = std::move(callback);
}

void ScriptRunner::setHostBridge(platform::android::AndroidHostBridge* bridge) {
    hostBridge_ = bridge;
}

void ScriptRunner::setFilesDir(std::string dir) {
    filesDir_ = std::move(dir);
}

void ScriptRunner::emitLine(const std::string& line) {
    OutputCallback cb;
    {
        std::lock_guard<std::mutex> lock(outputMutex_);
        cb = output_;
    }
    if (cb) {
        cb(line);
    }
}

void ScriptRunner::threadMain(std::string executionId, std::string content,
                              std::string language) {
    runSync(executionId, content, language, stopFlag_,
            [this](const std::string& line) { emitLine(line); });
    running_.store(false, std::memory_order_release);
}

bool ScriptRunner::runSync(const std::string& executionId, const std::string& content,
                           const std::string& language, std::atomic<bool>& stopFlag,
                           const OutputCallback& output) {
    (void)language;  // A1: Lua only

    sol::state lua;
    // Standard-library allowlist: base/string/math/table/os are enough for
    // ordinary scripts; io/package (filesystem, arbitrary loading) are not
    // exposed
    lua.open_libraries(sol::lib::base, sol::lib::string, sol::lib::math,
                       sol::lib::table, sol::lib::os);

    lua.set_function("print", [&lua, &stopFlag, &output](sol::variadic_args va) {
        luaPrint(lua, stopFlag, output, va);
    });

    lua["wingman"] = lua.create_table();
    lua["wingman"]["log"] = [&lua, &stopFlag, &output](sol::variadic_args va) {
        luaPrint(lua, stopFlag, output, va);
    };
    lua["wingman"]["sleep"] = [&stopFlag](double ms) { wingmanSleep(stopFlag, ms); };

    // A2 capability APIs (input/screen/vision): with a null bridge the
    // functions are still registered but degrade to false/nil (predictable
    // behavior without a host environment; see android_script_api.hpp)
    registerAndroidApis(lua, stopFlag, hostBridge_, filesDir_);

    // Register the instruction-count hook (the registry carries the stop
    // flag pointer)
    lua_State* L = lua.lua_state();
    lua_pushlightuserdata(L, &stopFlag);
    lua_rawsetp(L, LUA_REGISTRYINDEX, &kStopFlagKey);
    lua_sethook(L, stopHookThunk, LUA_MASKCOUNT, kHookInstructionCount);

    bool ok = true;
    sol::protected_function_result result = lua.safe_script(content, sol::script_pass_on_error);
    if (!result.valid()) {
        ok = false;
        const std::string err = [&]() -> std::string {
            try {
                sol::error e = result;
                return e.what();
            } catch (...) {
                return "unknown lua error";
            }
        }();
        output("[" + executionId + "] ERROR: " + err);
    } else if (stopFlag.load(std::memory_order_relaxed)) {
        ok = false;
        output("[" + executionId + "] stopped");
    } else {
        output("[" + executionId + "] finished");
    }

    lua_sethook(L, nullptr, 0, 0);
    return ok;
}

} // namespace wingman::android
