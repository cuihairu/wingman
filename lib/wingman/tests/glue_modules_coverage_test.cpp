#include <gtest/gtest.h>
#include "wingman/script/module_registry.hpp"
#include "wingman/script/iscript_engine.hpp"

using namespace wingman;
using namespace wingman::script;
using namespace wingman::script::modules;

// Coverage close-out (2026-09-30 batch): none of the exported functions of the three
// glue modules debugger / orchestration / security were ever called by any test
// (stub / pure-function surface, no platform branches).
// Locking down the return contracts via direct ModuleDescriptor calls — debugger is
// an intentional stub (returns false / empty sets), orchestration implements
// dependency scheduling (the rejection paths + unknown-ID contract are locked here;
// the behavior surface is covered by orchestration_module_test.cpp), and security is
// a thin wrapper over SecurityManager.

namespace {

// Copy the module by value before taking function pointers: getAllModules() returns a
// temporary vector, and returning &f directly inside the loop is a dangling pointer —
// on Linux it stays green only because the freed block is not reused, while the
// Windows Debug heap reuses/poisons it and all three cases go red (observed in CI on
// 2026-10-01; aligned with the getModule-by-value pattern of the other glue cases)
ModuleDescriptor getModule(const std::string& moduleName) {
    for (const auto& mod : getAllModules()) {
        if (mod.name == moduleName) return mod;
    }
    return {};
}

ScriptValue call(const std::string& moduleName, const std::string& fnName,
                 std::vector<ScriptValue> args = {}) {
    const auto mod = getModule(moduleName);
    const ModuleDescriptor::FunctionEntry* fn = nullptr;
    for (const auto& f : mod.functions) {
        if (f.name == fnName) { fn = &f; break; }
    }
    EXPECT_NE(fn, nullptr) << moduleName << "." << fnName;
    if (!fn) return ScriptValue::null();  // avoid dereferencing after a failed assert when the function is missing (prevents escalation to a crash)
    return (*fn)(args);
}

} // namespace

TEST(GlueDebuggerModuleTest, StubContract) {
    // Intentional stub: start is always false, stop is always null
    EXPECT_FALSE(call("debugger", "start").asBool());
    EXPECT_TRUE(call("debugger", "stop").isNull());
    // breakpoint only echoes the "file:line" identifier (real breakpoints are set on the IDE side)
    EXPECT_EQ(call("debugger", "breakpoint", {ScriptValue::fromString("a.lua"),
                                              ScriptValue::fromInt(12)}).asString(),
              "a.lua:12");
    EXPECT_EQ(call("debugger", "breakHere").asString(), "DEBUG_BREAK_HERE");
}

TEST(GlueOrchestrationModuleTest, RejectionAndUnknownIdContract) {
    // Bad definitions (missing args / non-object / no tasks) and unknown-ID query/cancel:
    // always rejected — independent of whether a workflow was already submitted in this
    // process (the global manager accumulates across cases, so no empty-set assertions)
    EXPECT_TRUE(call("orchestration", "submit_workflow").isNull());
    EXPECT_TRUE(call("orchestration", "submit_workflow",
                     {ScriptValue::fromString("nope")}).isNull());
    EXPECT_FALSE(call("orchestration", "cancel_workflow",
                      {ScriptValue::fromString("no-such-workflow")}).asBool());
    EXPECT_TRUE(call("orchestration", "get_workflow",
                     {ScriptValue::fromString("no-such-workflow")}).isNull());
}

TEST(GlueSecurityModuleTest, PassthroughContract) {
    const auto delay = call("security", "getRandomDelay");
    EXPECT_TRUE(delay.isInt() || delay.isFloat());
    EXPECT_GE(delay.asInt(), 0);

    const auto offset = call("security", "getRandomOffset");
    ASSERT_TRUE(offset.isArray());
    ASSERT_EQ(offset.size(), 2u);

    // Host environment probes: only the type is locked (values depend on the runtime
    // environment; truthiness is not asserted in the test)
    EXPECT_TRUE(call("security", "isDebuggerPresent").isBool());
    EXPECT_TRUE(call("security", "isRunningInVM").isBool());
    EXPECT_TRUE(call("security", "verifyIntegrity").isBool());

    // hashString goes through crypt::sha256 (64 hex chars); stable for the same input
    const auto h1 = call("security", "hashString", {ScriptValue::fromString("wingman")}).asString();
    const auto h2 = call("security", "hashString", {ScriptValue::fromString("wingman")}).asString();
    EXPECT_EQ(h1.size(), 64u);
    EXPECT_EQ(h1, h2);

    EXPECT_EQ(call("security", "generateRandomString", {ScriptValue::fromInt(16)}).asString().size(),
              16u);
    // filterSensitive replaces sensitive key names wholesale with "***" (pattern table in security.cpp)
    const auto filtered = call("security", "filterSensitive",
                               {ScriptValue::fromString("password=abc123")}).asString();
    EXPECT_EQ(filtered.find("password"), std::string::npos);
    EXPECT_NE(filtered.find("***"), std::string::npos);
}
