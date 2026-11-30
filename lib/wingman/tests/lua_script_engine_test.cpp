// LuaScriptEngine gap coverage (gcovr: lua_script_engine.cpp 55%, 75 lines uncovered).
//
// Coverage: initialize sandboxed/non-sandboxed branches and the require("wingman") hook (the install path
// fixed in round-1 had never been driven by non-sandboxed initialize), config.env injection,
// executeString/executeFile success and failure paths, the full callFunction chain (not found / argument conversion /
// return conversion / error propagation), registerModule functions called from Lua (including C++ exceptions
// propagating as Lua errors), set/getGlobal round trips, enable/disableSandbox semantics,
// print output capture (variadic tab separation + non-string via tostring, matching native Lua).
//
// Registration scope (no fake cases written):
// - initialize's catch branch (lastError + return false) is defensive close-out:
//   open_libraries / env injection / prelude have no reachable throw paths without fault injection;
//   no natural trigger exists, so no env-fault cases are manufactured;
// - the sandboxed/non-sandboxed open_libraries argument lines (sol variadic template expansion) have historically
//   shown no coverage attribution -- both branches do execute (sandbox via StandaloneMode, non-sandbox via this
//   file's cases); whether line attribution improves will be judged by this round's gcovr output;
// - setOutputCallback's "called before initialize -> print is not overridden" is the current real
//   contract (the callback is saved but set_function is blocked by the initialized_ gate); pinned as-is,
//   not asserted against ideal behavior.
//
// Platform note: pure engine API + std::filesystem (temporary .lua files), no POSIX/X11
// branches; Windows CI participates fully.

#include <gtest/gtest.h>

#include "wingman/lua/lua_script_engine.hpp"
#include "wingman/script/iscript_engine.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace wingman::script;
using wingman::lua::LuaScriptEngine;

class LuaScriptEngineTest : public ::testing::Test {
protected:
    // Per-case independent temporary .lua path (timestamp + sequence to avoid same-process/cross-process collisions)
    std::filesystem::path tempLuaFile(const std::string& content) {
        static int seq = 0;
        const auto name = "wm-luaengine-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
            "-" + std::to_string(++seq) + ".lua";
        const auto path = std::filesystem::temp_directory_path() / name;
        std::ofstream out(path);
        out << content;
        files_.push_back(path);
        return path;
    }

    void TearDown() override {
        std::error_code ec;
        for (const auto& path : files_) {
            std::filesystem::remove(path, ec);
        }
    }

    std::vector<std::filesystem::path> files_;
};

// ========== initialize: sandboxed and non-sandboxed branches ==========

TEST_F(LuaScriptEngineTest, SandboxInitRemovesDangerousGlobals) {
    LuaScriptEngine engine;
    EngineConfig config;
    config.sandboxed = true;
    ASSERT_TRUE(engine.initialize(config));

    // Full set that applySandbox sets to nil: io/os/debug/package + dofile/loadfile/load;
    // require is not on the disable list -- replaced by a controlled shim that resolves only the wingman table
    EXPECT_TRUE(engine.executeString(
        "return io == nil and os == nil and debug == nil and package == nil "
        "and dofile == nil and loadfile == nil and load == nil and require ~= nil"));
}

TEST_F(LuaScriptEngineTest, NonSandboxInitOpensFullStdlib) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize()); // default config.sandboxed = false

    EXPECT_TRUE(engine.executeString(
        "return io ~= nil and os ~= nil and debug ~= nil and package ~= nil "
        "and dofile ~= nil and load ~= nil and require ~= nil"));
}

TEST_F(LuaScriptEngineTest, RequireWingmanResolvesInNonSandboxMode) {
    // The package.preload["wingman"] hook is only installed in non-sandboxed mode (sandbox package is nil,
    // the prelude referencing nil would throw -- the round-1 fix moved the hook into the !sandboxed branch)
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());

    ASSERT_TRUE(engine.executeString("wingman_req = require(\"wingman\")"));
    const auto required = engine.getGlobal("wingman_req");
    EXPECT_TRUE(required.isObject()) << "require(\"wingman\") should resolve to the wingman table";
}

TEST_F(LuaScriptEngineTest, SandboxRequireWingmanResolvesToGlobalTable) {
    LuaScriptEngine engine;
    EngineConfig config;
    config.sandboxed = true;
    ASSERT_TRUE(engine.initialize(config));

    // applySandbox's require shim resolves only the in-memory wingman table
    EXPECT_TRUE(engine.executeString("return require(\"wingman\") == wingman"));
    const auto required = engine.getGlobal("wingman");
    EXPECT_TRUE(required.isObject());
}

TEST_F(LuaScriptEngineTest, SandboxRequireRejectsOtherModules) {
    LuaScriptEngine engine;
    EngineConfig config;
    config.sandboxed = true;
    ASSERT_TRUE(engine.initialize(config));

    // Module names beyond the shim error explicitly, with no file-loading bypass
    EXPECT_FALSE(engine.executeString("require(\"io\")"));
    EXPECT_FALSE(engine.executeString("require(\"other\")"));
    EXPECT_FALSE(engine.getLastError().empty());
}

TEST_F(LuaScriptEngineTest, SandboxRequireSeesRegisteredModules) {
    LuaScriptEngine engine;
    EngineConfig config;
    config.sandboxed = true;
    ASSERT_TRUE(engine.initialize(config));

    ModuleDescriptor mod;
    mod.name = "wmtest";
    mod.functions.push_back({"add",
        [](const std::vector<ScriptValue>& args) {
            int64_t sum = 0;
            for (const auto& a : args) sum += a.asInt();
            return ScriptValue::fromInt(sum);
        },
        "x:int, y:int -> int"});
    engine.registerModule(mod);

    // Sandbox scripts use the current idiom require("wingman") then fetch the module, equivalent to reading the global table
    ASSERT_TRUE(engine.executeString("wm_sum = require(\"wingman\").wmtest.add(2, 5)"));
    const auto sum = engine.getGlobal("wm_sum");
    EXPECT_TRUE(sum.isInt());
    EXPECT_EQ(sum.intVal, 7);
}

TEST_F(LuaScriptEngineTest, EnvVarsExposedAsUnderscoreENVGlobals) {
    LuaScriptEngine engine;
    EngineConfig config;
    config.env = {{"token", "abc"}, {"region", "eu"}};
    ASSERT_TRUE(engine.initialize(config));

    const auto token = engine.getGlobal("_ENV_token");
    const auto region = engine.getGlobal("_ENV_region");
    EXPECT_TRUE(token.isString());
    EXPECT_EQ(token.asString(), "abc");
    EXPECT_TRUE(region.isString());
    EXPECT_EQ(region.asString(), "eu");
}

TEST_F(LuaScriptEngineTest, InitializeIsIdempotent) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());
    EXPECT_TRUE(engine.initialize()); // initialized_ early-returns, state not rebuilt
    EXPECT_TRUE(engine.executeString("return 1")); // state still usable
}

// ========== executeString / executeFile ==========

TEST_F(LuaScriptEngineTest, ExecuteStringReportsFailureWithLastError) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());

    EXPECT_TRUE(engine.executeString("return 1 + 1"));

    // Syntax error: safe_script result invalid -> lastError non-empty
    EXPECT_FALSE(engine.executeString("this is ((( not lua"));
    EXPECT_FALSE(engine.getLastError().empty());

    // Runtime error: the error() message lands in lastError
    EXPECT_FALSE(engine.executeString("error(\"boom\")"));
    EXPECT_NE(engine.getLastError().find("boom"), std::string::npos);
}

TEST_F(LuaScriptEngineTest, ExecuteFileSuccessAndMissingFileFailure) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());

    const auto good = tempLuaFile("wingman_file_ran = true\n");
    EXPECT_TRUE(engine.executeFile(good.string()));
    EXPECT_TRUE(engine.getGlobal("wingman_file_ran").asBool(false));

    EXPECT_FALSE(engine.executeFile("/nonexistent/path/wm-nope.lua"));
    EXPECT_FALSE(engine.getLastError().empty());
}

TEST_F(LuaScriptEngineTest, ExecutionBeforeInitializeFails) {
    LuaScriptEngine engine;
    ScriptValue out;
    EXPECT_FALSE(engine.executeString("return 1"));
    EXPECT_FALSE(engine.executeFile("/nonexistent/x.lua"));
    EXPECT_FALSE(engine.callFunction("any", {}, out));
}

// ========== callFunction ==========

TEST_F(LuaScriptEngineTest, CallFunctionNotFoundReportsError) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());

    ScriptValue out;
    EXPECT_FALSE(engine.callFunction("no_such_fn", {}, out));
    EXPECT_EQ(engine.getLastError(), "Function not found: no_such_fn");
}

TEST_F(LuaScriptEngineTest, CallFunctionPassesArgsAndReturnsSum) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());
    ASSERT_TRUE(engine.executeString("function wm_add(a, b) return a + b end"));

    ScriptValue out;
    EXPECT_TRUE(engine.callFunction("wm_add",
        {ScriptValue::fromInt(3), ScriptValue::fromInt(4)}, out));
    EXPECT_TRUE(out.isInt());
    EXPECT_EQ(out.intVal, 7);
}

TEST_F(LuaScriptEngineTest, CallFunctionErrorSurfacesInLastError) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());
    ASSERT_TRUE(engine.executeString("function wm_boom() error(\"kapow\") end"));

    ScriptValue out;
    EXPECT_FALSE(engine.callFunction("wm_boom", {}, out));
    EXPECT_NE(engine.getLastError().find("kapow"), std::string::npos);
}

TEST_F(LuaScriptEngineTest, CallFunctionNilReturnYieldsNullValue) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());
    ASSERT_TRUE(engine.executeString("function wm_nil() return nil end"));

    ScriptValue out;
    EXPECT_TRUE(engine.callFunction("wm_nil", {}, out));
    EXPECT_TRUE(out.isNull());
}

TEST_F(LuaScriptEngineTest, CallFunctionConvertsMixedScalarArgs) {
    // toLuaObject three scalar conversions + Lua-side tostring (int prints without .0)
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());
    ASSERT_TRUE(engine.executeString(
        "function wm_cat(a, b, c) return tostring(a) .. tostring(b) .. tostring(c) end"));

    ScriptValue out;
    EXPECT_TRUE(engine.callFunction("wm_cat",
        {ScriptValue::fromString("x"), ScriptValue::fromBool(true), ScriptValue::fromInt(42)},
        out));
    EXPECT_TRUE(out.isString());
    EXPECT_EQ(out.asString(), "xtrue42");
}

TEST_F(LuaScriptEngineTest, CallFunctionPreservesIntegerVsFloat) {
    // Lua 5.4 numbers preserve integrality: lua_isinteger splits Int/Float (marshal contract)
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());
    ASSERT_TRUE(engine.executeString("function wm_id(a) return a end"));

    ScriptValue asInt;
    ASSERT_TRUE(engine.callFunction("wm_id", {ScriptValue::fromInt(-42)}, asInt));
    EXPECT_TRUE(asInt.isInt());
    EXPECT_EQ(asInt.intVal, -42);

    ScriptValue asFloat;
    ASSERT_TRUE(engine.callFunction("wm_id", {ScriptValue::fromFloat(2.5)}, asFloat));
    EXPECT_TRUE(asFloat.isFloat());
    EXPECT_DOUBLE_EQ(asFloat.floatVal, 2.5);
}

// ========== registerModule ==========

TEST_F(LuaScriptEngineTest, RegisteredModuleFunctionCallableFromLua) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());

    ModuleDescriptor mod;
    mod.name = "wmtest";
    mod.functions.push_back({"add",
        [](const std::vector<ScriptValue>& args) {
            int64_t sum = 0;
            for (const auto& a : args) sum += a.asInt();
            return ScriptValue::fromInt(sum);
        },
        "x:int, y:int -> int"});
    engine.registerModule(mod);

    // Registered function called from Lua: drives the registered lambda's argument collection + funcCopy call + return conversion
    ASSERT_TRUE(engine.executeString("wm_sum = wingman.wmtest.add(2, 5)"));
    const auto sum = engine.getGlobal("wm_sum");
    EXPECT_TRUE(sum.isInt());
    EXPECT_EQ(sum.intVal, 7);
}

TEST_F(LuaScriptEngineTest, RegisteredModuleFunctionReceivesArgValues) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());

    ModuleDescriptor mod;
    mod.name = "wmtest";
    mod.functions.push_back({"echo",
        [](const std::vector<ScriptValue>& args) {
            return ScriptValue::fromString("echo:" +
                (args.empty() ? std::string() : args[0].asString()));
        },
        "s:string -> string"});
    engine.registerModule(mod);

    ASSERT_TRUE(engine.executeString("wm_echo = wingman.wmtest.echo(\"hi\")"));
    EXPECT_EQ(engine.getGlobal("wm_echo").asString(), "echo:hi");
}

TEST_F(LuaScriptEngineTest, RegisteredModuleThrowingPropagatesAsLuaError) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());

    ModuleDescriptor mod;
    mod.name = "wmtest";
    mod.functions.push_back({"boom",
        [](const std::vector<ScriptValue>&) -> ScriptValue {
            throw std::runtime_error("c++ boom");
        },
        "() -> error"});
    engine.registerModule(mod);

    // C++ exception -> rethrown as sol::error -> executeString reports failure + lastError
    EXPECT_FALSE(engine.executeString("wingman.wmtest.boom()"));
    EXPECT_NE(engine.getLastError().find("c++ boom"), std::string::npos);
}

TEST_F(LuaScriptEngineTest, RegisterModuleBeforeInitializeIsIgnored) {
    LuaScriptEngine engine;
    ModuleDescriptor mod;
    mod.name = "early";
    mod.functions.push_back({"f", [](const std::vector<ScriptValue>&) {
        return ScriptValue::null();
    }, "() -> nil"});
    engine.registerModule(mod); // uninitialized: no-op, no crash

    ASSERT_TRUE(engine.initialize());
    // wingman table exists but the early module was never registered
    EXPECT_TRUE(engine.executeString("return wingman.early == nil"));
}

// ========== set/getGlobal ==========

TEST_F(LuaScriptEngineTest, GlobalRoundTripAllScalarTypes) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());

    engine.setGlobal("g_int", ScriptValue::fromInt(-7));
    engine.setGlobal("g_str", ScriptValue::fromString("s"));
    engine.setGlobal("g_bool", ScriptValue::fromBool(true));
    engine.setGlobal("g_float", ScriptValue::fromFloat(1.5));

    const auto i = engine.getGlobal("g_int");
    EXPECT_TRUE(i.isInt());
    EXPECT_EQ(i.intVal, -7);

    const auto s = engine.getGlobal("g_str");
    EXPECT_TRUE(s.isString());
    EXPECT_EQ(s.asString(), "s");

    const auto b = engine.getGlobal("g_bool");
    EXPECT_TRUE(b.isBool());
    EXPECT_EQ(b.boolVal, true);

    const auto f = engine.getGlobal("g_float");
    EXPECT_TRUE(f.isFloat());
    EXPECT_DOUBLE_EQ(f.floatVal, 1.5);
}

TEST_F(LuaScriptEngineTest, GetGlobalUnknownYieldsNull) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());
    EXPECT_TRUE(engine.getGlobal("never_set").isNull());
}

TEST_F(LuaScriptEngineTest, GlobalAccessBeforeInitializeIsNoop) {
    LuaScriptEngine engine;
    engine.setGlobal("g", ScriptValue::fromInt(1)); // no crash
    EXPECT_TRUE(engine.getGlobal("g").isNull());
}

// ========== Engine identity ==========

TEST_F(LuaScriptEngineTest, LanguageNameAndExtensions) {
    LuaScriptEngine engine;
    EXPECT_EQ(engine.getLanguageName(), "lua");
    const auto exts = engine.getSupportedExtensions();
    ASSERT_EQ(exts.size(), 1u);
    EXPECT_EQ(exts[0], ".lua");
}

// ========== Sandbox toggle ==========

TEST_F(LuaScriptEngineTest, EnableSandboxAfterInitStripsDangerousGlobals) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize()); // non-sandboxed: io available
    ASSERT_TRUE(engine.executeString("return io ~= nil"));

    engine.enableSandbox(EngineConfig{});
    EXPECT_TRUE(engine.executeString(
        "return io == nil and os == nil and debug == nil and package == nil"));
}

TEST_F(LuaScriptEngineTest, DisableSandboxRestoresOnlyIoOsDebug) {
    // Contract (pinned as-is): disableSandbox only reopens the io/os/debug three libraries --
    // package is not restored (applySandbox set it to nil with no restore path); require keeps
    // the sandbox shim (only wingman resolvable), not upgraded to full package semantics
    LuaScriptEngine engine;
    EngineConfig config;
    config.sandboxed = true;
    ASSERT_TRUE(engine.initialize(config));

    engine.disableSandbox();
    EXPECT_TRUE(engine.executeString(
        "return os ~= nil and io ~= nil and debug ~= nil "
        "and package == nil and require ~= nil"));
}

TEST_F(LuaScriptEngineTest, DisableSandboxBeforeInitializeIsNoop) {
    LuaScriptEngine engine;
    engine.disableSandbox(); // initialized_ gate: no crash
    EXPECT_TRUE(engine.initialize());
    EXPECT_TRUE(engine.executeString("return os ~= nil"));
}

// ========== print output capture ==========

TEST_F(LuaScriptEngineTest, OutputCallbackCapturesSimplePrint) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());

    std::string captured;
    engine.setOutputCallback([&captured](const std::string& line) { captured = line; });
    ASSERT_TRUE(engine.executeString("print(\"hello\")"));
    EXPECT_EQ(captured, "hello");
}

TEST_F(LuaScriptEngineTest, OutputCallbackFormatsMixedArgsLikeLua) {
    // Variadic arguments tab-separated; non-string values go through Lua tostring (int without .0, bool lowercase)
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());

    std::string captured;
    engine.setOutputCallback([&captured](const std::string& line) { captured = line; });
    ASSERT_TRUE(engine.executeString("print(\"a\", 42, true, 2.5)"));
    EXPECT_EQ(captured, "a\t42\ttrue\t2.5");
}

TEST_F(LuaScriptEngineTest, OutputCallbackEmptyPrintYieldsEmptyLine) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());

    int calls = 0;
    std::string captured = "sentinel";
    engine.setOutputCallback([&](const std::string& line) {
        ++calls;
        captured = line;
    });
    ASSERT_TRUE(engine.executeString("print()"));
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(captured, ""); // zero variadic args: empty-string callback (loop body never runs)
}

TEST_F(LuaScriptEngineTest, OutputCallbackSetBeforeInitializeDoesNotCapture) {
    // Contract pinned as-is: calling setOutputCallback before initialize only saves the callback;
    // the print override (set_function) is skipped by the initialized_ gate -- capture has no effect.
    // Callers (ScriptManager etc.) must install the callback after initialize.
    LuaScriptEngine engine;
    int calls = 0;
    engine.setOutputCallback([&](const std::string&) { ++calls; });
    ASSERT_TRUE(engine.initialize());
    ASSERT_TRUE(engine.executeString("print(\"lost\")"));
    EXPECT_EQ(calls, 0);
}

// ========== shutdown ==========

TEST_F(LuaScriptEngineTest, ShutdownDisablesExecutionAndIsIdempotent) {
    LuaScriptEngine engine;
    ASSERT_TRUE(engine.initialize());
    engine.shutdown();
    EXPECT_FALSE(engine.executeString("return 1"));
    engine.shutdown(); // second shutdown does not crash
}

} // namespace
