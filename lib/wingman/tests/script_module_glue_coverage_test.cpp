// Gap-filling for the script_module.cpp glue layer (2026-09-22, fifth coverage
// batch): the 12 wingman.script.* functions had zero coverage -- no test injected
// a ScriptManager into g_scriptManager (a runtime-only entry point). This file
// walks the full chain with a real ScriptManager (wingman::lua registered
// engine) plus RAII injection: real script lifecycle via load/run/getState/list,
// the env/config/hotReload global interfaces, and all defensive branches for a
// null mgr and insufficient arguments.
#include <gtest/gtest.h>
#include "test_helpers.hpp" // statically initializes WINGMAN_CONFIG_DIR -> temp dir

#include "wingman/script/module_registry.hpp"
#include "wingman/script/runtime_injections.hpp"
#include "wingman/script_manager.hpp"

#include <fstream>

#ifdef WINGMAN_HAS_LUA
#include "wingman/lua/lua_script_engine.hpp"
#endif

using namespace wingman;
using wingman::script::ScriptValue;
using wingman::script::ModuleDescriptor;
using wingman::script::modules::getAllModules;

namespace {

const ModuleDescriptor::FunctionEntry* findFn(const ModuleDescriptor& mod, const std::string& name) {
    for (const auto& f : mod.functions) {
        if (f.name == name) return &f;
    }
    return nullptr;
}

ScriptValue call(const ModuleDescriptor& mod, const std::string& name,
                 std::vector<ScriptValue> args = {}) {
    const auto* fn = findFn(mod, name);
    EXPECT_NE(fn, nullptr) << "missing function: " << name;
    if (!fn) return ScriptValue::null();
    return (*fn)(args);
}

std::string writeScript(const std::string& name, const std::string& content) {
    std::string path = std::string(::testing::TempDir()) + name;
    std::ofstream f(path);
    f << content;
    return path;
}

// Injection RAII: must reset at case end, so a leaked global pointer does not affect other cases
class ScriptModuleGlueTest : public ::testing::Test {
protected:
    void SetUp() override {
#ifdef WINGMAN_HAS_LUA
        wingman::lua::registerLuaEngine();
#endif
        mgr_.setOutputCallback([](const std::string&, const std::string&) {});
        script::setScriptManager(&mgr_);
        mod_ = getModule();
        ASSERT_FALSE(mod_.name.empty());
    }

    void TearDown() override {
        script::setScriptManager(nullptr);
    }

    static ModuleDescriptor getModule() {
        for (auto& m : getAllModules()) {
            if (m.name == "script") return m;
        }
        return {};
    }

    ScriptManager mgr_;
    ModuleDescriptor mod_;
};

} // namespace

// ========== all default branches when mgr is null ==========

TEST_F(ScriptModuleGlueTest, NullManagerReturnsDefaults) {
    script::setScriptManager(nullptr);

    EXPECT_EQ(call(mod_, "list").isArray(), true);
    EXPECT_EQ(call(mod_, "list").arrayVal.size(), 0u);
    EXPECT_EQ(call(mod_, "getState", {ScriptValue::fromString("x")}).asString(), "");
    EXPECT_EQ(call(mod_, "getStats", {ScriptValue::fromString("x")}).isNull(), true);
    EXPECT_EQ(call(mod_, "isRunning", {ScriptValue::fromString("x")}).asBool(), false);
    EXPECT_EQ(call(mod_, "has", {ScriptValue::fromString("x")}).asBool(), false);
    EXPECT_EQ(call(mod_, "reload", {ScriptValue::fromString("x")}).asBool(), false);
    EXPECT_EQ(call(mod_, "run", {ScriptValue::fromString("x")}).asBool(), false);
    EXPECT_EQ(call(mod_, "stop", {ScriptValue::fromString("x")}).asBool(), false);
    EXPECT_EQ(call(mod_, "setEnv", {ScriptValue::fromString("n"), ScriptValue::fromString("k"),
                                    ScriptValue::fromString("v")}).asBool(), false);
    EXPECT_EQ(call(mod_, "getEnv", {ScriptValue::fromString("n"), ScriptValue::fromString("k")}).asString(), "");
    EXPECT_EQ(call(mod_, "setConfig", {ScriptValue::fromString("k"), ScriptValue::fromString("v")}).asBool(), false);
    EXPECT_EQ(call(mod_, "getConfig", {ScriptValue::fromString("k")}).asString(), "");
    EXPECT_EQ(call(mod_, "setHotReload", {ScriptValue::fromBool(true)}).asBool(), false);
    EXPECT_EQ(call(mod_, "load", {ScriptValue::fromString("n"), ScriptValue::fromString("p")}).asBool(), false);
}

// ========== insufficient-argument defensive branches (with mgr) ==========

TEST_F(ScriptModuleGlueTest, InsufficientArgsReturnDefaults) {
    EXPECT_EQ(call(mod_, "getState").asString(), "");
    EXPECT_EQ(call(mod_, "isRunning").asBool(), false);
    EXPECT_EQ(call(mod_, "has").asBool(), false);
    EXPECT_EQ(call(mod_, "reload").asBool(), false);
    EXPECT_EQ(call(mod_, "run").asBool(), false);
    EXPECT_EQ(call(mod_, "stop").asBool(), false);
    // setEnv needs 3 args / getEnv needs 2
    EXPECT_EQ(call(mod_, "setEnv", {ScriptValue::fromString("k")}).asBool(), false);
    EXPECT_EQ(call(mod_, "getEnv", {ScriptValue::fromString("n")}).asString(), "");
    EXPECT_EQ(call(mod_, "setConfig", {ScriptValue::fromString("k")}).asBool(), false);
    EXPECT_EQ(call(mod_, "getConfig").asString(), "");
    EXPECT_EQ(call(mod_, "setHotReload").asBool(), false);
    EXPECT_EQ(call(mod_, "load", {ScriptValue::fromString("n")}).asBool(), false);
}

// ========== load + list lifecycle ==========

TEST_F(ScriptModuleGlueTest, LoadWithConfigObjectAndList) {
    const auto path = writeScript("glue_list.lua", "return 1\n");
    std::unordered_map<std::string, ScriptValue> cfg;
    cfg["autoReload"] = ScriptValue::fromBool(true);
    cfg["sandboxed"] = ScriptValue::fromBool(false);
    cfg["timeoutMs"] = ScriptValue::fromInt(12345);
    EXPECT_EQ(call(mod_, "load", {ScriptValue::fromString("glue_list"),
                                  ScriptValue::fromString(path),
                                  ScriptValue::fromObject(std::move(cfg))}).asBool(), true);

    // The three config fields take effect (checked against manager internal state directly)
    const auto info = mgr_.getScriptInfo("glue_list");
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->config.autoReload, true);
    EXPECT_EQ(info->config.sandboxed, false);
    EXPECT_EQ(info->config.timeoutMs, 12345);

    // list outputs all infoToValue fields
    const auto arr = call(mod_, "list").arrayVal;
    ASSERT_GE(arr.size(), 1u);
    const ScriptValue* entry = nullptr;
    for (const auto& v : arr) {
        if (v.get("name") && v.get("name")->asString() == "glue_list") { entry = &v; break; }
    }
    ASSERT_NE(entry, nullptr);
    EXPECT_EQ(entry->get("path")->asString(), path);
    EXPECT_EQ(entry->get("state")->asString(), "unloaded");
    EXPECT_EQ(entry->get("language")->asString(), "lua");
    EXPECT_EQ(entry->get("lastError"), nullptr); // no lastError key when there is no error
}

TEST_F(ScriptModuleGlueTest, ListIncludesLastErrorAfterFailure) {
    const auto path = writeScript("glue_bad.lua", "this is not valid lua\n");
    ASSERT_TRUE(mgr_.loadScript("glue_bad", path));
    EXPECT_FALSE(mgr_.runScript("glue_bad")); // syntax error: run returns false, error lands in lastError

    const auto arr = call(mod_, "list").arrayVal;
    const ScriptValue* entry = nullptr;
    for (const auto& v : arr) {
        if (v.get("name") && v.get("name")->asString() == "glue_bad") { entry = &v; break; }
    }
    ASSERT_NE(entry, nullptr);
    EXPECT_EQ(entry->get("state")->asString(), "error");
    ASSERT_NE(entry->get("lastError"), nullptr);
    EXPECT_FALSE(entry->get("lastError")->asString().empty());
}

// ========== getState / isRunning / has / run / stop / reload ==========

TEST_F(ScriptModuleGlueTest, StateQueriesAndLifecycle) {
    const auto path = writeScript("glue_life.lua", "return 42\n");
    ASSERT_TRUE(mgr_.loadScript("glue_life", path));

    EXPECT_EQ(call(mod_, "getState", {ScriptValue::fromString("glue_life")}).asString(), "unloaded");
    EXPECT_EQ(call(mod_, "getState", {ScriptValue::fromString("nope")}).asString(), "unknown");
    // Under the synchronous execution model, runScript returns only after completed, so there is no running intermediate state
    EXPECT_EQ(call(mod_, "isRunning", {ScriptValue::fromString("glue_life")}).asBool(), false);

    EXPECT_EQ(call(mod_, "has", {ScriptValue::fromString("glue_life")}).asBool(), true);
    EXPECT_EQ(call(mod_, "has", {ScriptValue::fromString("nope")}).asBool(), false);

    EXPECT_EQ(call(mod_, "run", {ScriptValue::fromString("glue_life")}).asBool(), true);
    EXPECT_EQ(call(mod_, "getState", {ScriptValue::fromString("glue_life")}).asString(), "completed");

    // stop returns false in the completed state (not running/paused/starting)
    EXPECT_EQ(call(mod_, "stop", {ScriptValue::fromString("glue_life")}).asBool(), false);
    EXPECT_EQ(call(mod_, "stop", {ScriptValue::fromString("nope")}).asBool(), false);

    EXPECT_EQ(call(mod_, "reload", {ScriptValue::fromString("glue_life")}).asBool(), true);
    EXPECT_EQ(call(mod_, "reload", {ScriptValue::fromString("nope")}).asBool(), false);
    // reload rebuilds the engine, state becomes loaded (distinct from the unloaded state of an initial loadScript registration)
    EXPECT_EQ(call(mod_, "getState", {ScriptValue::fromString("glue_life")}).asString(), "loaded");
}

// ========== env / config / hotReload ==========

TEST_F(ScriptModuleGlueTest, EnvAndConfigRoundtrip) {
    // setEnv/getEnv operate on manager-global environment (the name arg is kept for call-shape compatibility)
    EXPECT_EQ(call(mod_, "setEnv", {ScriptValue::fromString("any"),
                                    ScriptValue::fromString("GLUE_KEY"),
                                    ScriptValue::fromString("glue-val")}).asBool(), true);
    EXPECT_EQ(call(mod_, "getEnv", {ScriptValue::fromString("any"),
                                    ScriptValue::fromString("GLUE_KEY")}).asString(), "glue-val");
    EXPECT_EQ(call(mod_, "getEnv", {ScriptValue::fromString("any"),
                                    ScriptValue::fromString("MISSING_KEY")}).asString(), "");

    EXPECT_EQ(call(mod_, "setConfig", {ScriptValue::fromString("glue.config"),
                                       ScriptValue::fromString("v1")}).asBool(), true);
    EXPECT_EQ(call(mod_, "getConfig", {ScriptValue::fromString("glue.config")}).asString(), "v1");
    EXPECT_EQ(call(mod_, "getConfig", {ScriptValue::fromString("glue.missing")}).asString(), "");
}

TEST_F(ScriptModuleGlueTest, SetHotReloadBothWays) {
    EXPECT_EQ(call(mod_, "setHotReload", {ScriptValue::fromBool(true)}).asBool(), true);
    EXPECT_EQ(call(mod_, "setHotReload", {ScriptValue::fromBool(false)}).asBool(), true);
}

// ========== getStats (261 execution-stats glue surface) ==========

TEST_F(ScriptModuleGlueTest, GetStatsAfterRealRun) {
    const auto path = writeScript("glue_stats.lua", "return 5\n");
    ASSERT_TRUE(mgr_.loadScript("glue_stats", path));
    ASSERT_TRUE(mgr_.runScript("glue_stats"));

    auto stats = call(mod_, "getStats", {ScriptValue::fromString("glue_stats")});
    ASSERT_TRUE(stats.isObject());
    EXPECT_EQ(stats.get("runCount")->asInt(), 1);
    EXPECT_EQ(stats.get("successCount")->asInt(), 1);
    EXPECT_EQ(stats.get("failCount")->asInt(), 0);
    EXPECT_GE(stats.get("lastRunAt")->asInt(), 1);
    EXPECT_TRUE(stats.get("lastDurationMs") && stats.get("totalDurationMs"));

    // Unknown name returns null (the with-mgr branch)
    EXPECT_EQ(call(mod_, "getStats", {ScriptValue::fromString("glue_ghost")}).isNull(), true);
    // Insufficient arguments return null
    EXPECT_EQ(call(mod_, "getStats").isNull(), true);
}
