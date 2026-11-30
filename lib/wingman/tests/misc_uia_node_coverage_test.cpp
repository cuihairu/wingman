// misc_modules.cpp sixth-batch gap supplement: uia module (all lookup paths
// under the Linux stub), bt action callable RUNNING/FAILURE mapping tick,
// bt.status/remove with unknown trees, bt.wait construction,
// smarttrigger.setCheckInterval existing path, node.sendHeartbeat,
// ocr.recognize text field.
// The UIElement 12 method closure bodies and uiaElementRegistry are
// unreachable on Linux (no platform UIA backend produces real element
// instances, see docs); this file covers everything reachable.
#include <gtest/gtest.h>
#include "test_helpers.hpp" // static init of WINGMAN_CONFIG_DIR -> temp directory
#include "wingman/script/module_registry.hpp"
#include "wingman/script/iscript_engine.hpp"

using namespace wingman;
using namespace wingman::script;
using namespace wingman::script::modules;

namespace {

ModuleDescriptor getModule(const std::string& name) {
    for (auto& mod : getAllModules()) {
        if (mod.name == name) return mod;
    }
    return {};
}

const ModuleDescriptor::FunctionEntry* findFunction(const ModuleDescriptor& mod, const std::string& name) {
    for (const auto& f : mod.functions) {
        if (f.name == name) return &f;
    }
    return nullptr;
}

ScriptValue call(const ModuleDescriptor& mod, const std::string& name,
                 std::vector<ScriptValue> args = {}) {
    const auto* fn = findFunction(mod, name);
    EXPECT_NE(fn, nullptr) << "missing function: " << name;
    if (!fn) return ScriptValue::null();
    return (*fn)(args);
}

ScriptValue callable(ScriptValue::CallableFunc fn, bool threadSafe = false) {
    return ScriptValue::fromCallable(std::move(fn), threadSafe);
}

} // anonymous namespace

// ========== uia: all lookup functions return null/empty arrays with no backend on Linux ==========

TEST(UiaModuleGlueTest, AllFindFunctionsReturnNullWithoutBackend) {
#ifdef _WIN32
    // Windows has a real UIA Automation backend (a system service), so lookups
    // return real elements instead of null -- the "no backend returns null"
    // semantics hold only under the Linux stub (Windows CI observed a non-null
    // from_foreground)
    GTEST_SKIP() << "UIA backend exists on Windows; null-return semantics are Linux-stub only";
#endif
    const auto mod = getModule("uia");
    ASSERT_EQ(mod.name, "uia");

    EXPECT_TRUE(call(mod, "from_foreground").isNull());
    EXPECT_TRUE(call(mod, "from_point", {ScriptValue::fromInt(5), ScriptValue::fromInt(6)}).isNull());
    EXPECT_TRUE(call(mod, "from_point").isNull()); // missing arg defaults to 0,0
    EXPECT_TRUE(call(mod, "from_window", {ScriptValue::fromInt(123)}).isNull());
    EXPECT_TRUE(call(mod, "find_by_name", {ScriptValue::fromString("btn")}).isNull());
    EXPECT_TRUE(call(mod, "find_by_id", {ScriptValue::fromString("id-1")}).isNull());
    EXPECT_TRUE(call(mod, "find_button", {ScriptValue::fromString("OK")}).isNull());
    EXPECT_TRUE(call(mod, "find_edit", {ScriptValue::fromString("user")}).isNull());
    EXPECT_TRUE(call(mod, "find_text", {ScriptValue::fromString("hello")}).isNull());
    // Control-specific lookups (CheckBox/RadioButton/ComboBox/ListBox/ListItem roles)
    EXPECT_TRUE(call(mod, "find_check_box", {ScriptValue::fromString("agree")}).isNull());
    EXPECT_TRUE(call(mod, "find_radio_button", {ScriptValue::fromString("opt")}).isNull());
    EXPECT_TRUE(call(mod, "find_combo_box", {ScriptValue::fromString("city")}).isNull());
    EXPECT_TRUE(call(mod, "find_list", {ScriptValue::fromString("items")}).isNull());
    EXPECT_TRUE(call(mod, "find_list_item", {ScriptValue::fromString("row1")}).isNull());
    EXPECT_TRUE(call(mod, "find_tree", {ScriptValue::fromString("tree")}).isNull());
    EXPECT_TRUE(call(mod, "find_tree_item", {ScriptValue::fromString("node")}).isNull());
    // Extended control lookups (MenuItem/Hyperlink/Image/Slider/Spinner/ProgressBar/Tab/TabItem)
    EXPECT_TRUE(call(mod, "find_menu_item", {ScriptValue::fromString("open")}).isNull());
    EXPECT_TRUE(call(mod, "find_hyperlink", {ScriptValue::fromString("detail")}).isNull());
    EXPECT_TRUE(call(mod, "find_image", {ScriptValue::fromString("logo")}).isNull());
    EXPECT_TRUE(call(mod, "find_slider", {ScriptValue::fromString("volume")}).isNull());
    EXPECT_TRUE(call(mod, "find_spinner", {ScriptValue::fromString("count")}).isNull());
    EXPECT_TRUE(call(mod, "find_progress_bar", {ScriptValue::fromString("load")}).isNull());
    EXPECT_TRUE(call(mod, "find_tab", {ScriptValue::fromString("general")}).isNull());
    EXPECT_TRUE(call(mod, "find_tab_item", {ScriptValue::fromString("advanced")}).isNull());
    EXPECT_TRUE(call(mod, "wait_for_name",
                     {ScriptValue::fromString("never"), ScriptValue::fromInt(1)}).isNull());
    // Wait family (Phase 3): all time out and return null with no backend
    EXPECT_TRUE(call(mod, "wait_for_id",
                     {ScriptValue::fromString("no-such-id"), ScriptValue::fromInt(1)}).isNull());
    EXPECT_TRUE(call(mod, "wait_for_role",
                     {ScriptValue::fromInt(0), ScriptValue::fromInt(1)}).isNull());
    EXPECT_TRUE(call(mod, "wait_for_role").isNull()); // missing arg defaults to role=0, timeout=3000
    EXPECT_TRUE(call(mod, "wait_for",
                     {ScriptValue::fromInt(0), ScriptValue::fromInt(1)}).isNull()); // non-object selector
    EXPECT_TRUE(call(mod, "wait_for").isNull()); // missing arg is safe

    // Selector object with all fields parsed (no backend -> null; construction doesn't crash)
    std::unordered_map<std::string, ScriptValue> sel;
    sel["name"] = ScriptValue::fromString("btn");
    sel["id"] = ScriptValue::fromString("id-1");
    sel["className"] = ScriptValue::fromString("Button");
    sel["role"] = ScriptValue::fromInt(50000);
    sel["text"] = ScriptValue::fromString("OK");
    EXPECT_TRUE(call(mod, "wait_for",
                     {ScriptValue::fromObject(std::move(sel)), ScriptValue::fromInt(1)}).isNull());

    const auto all = call(mod, "find_all_by_control_type", {ScriptValue::fromInt(0)});
    EXPECT_TRUE(all.isArray());
    EXPECT_EQ(all.size(), 0u);
}

// ========== uia: all defensive branches of event listeners (including no-backend path after threadSafe passes) ==========

TEST(UiaModuleGlueTest, EventListenersAllBranches) {
    const auto mod = getModule("uia");
    ASSERT_EQ(mod.name, "uia");

    // missing callable / non-callable -> 0
    EXPECT_EQ(call(mod, "on_property_changed", {ScriptValue::fromString("x")}).asInt(), 0);
    EXPECT_EQ(call(mod, "on_property_changed",
                   {ScriptValue::fromString("x"), ScriptValue::fromBool(true)}).asInt(), 0);
    // non-thread-safe callable (simulating Lua) -> emit uia.error then 0
    EXPECT_EQ(call(mod, "on_property_changed",
                   {ScriptValue::fromString("x"),
                    callable([](const std::vector<ScriptValue>&) { return ScriptValue::null(); })}).asInt(), 0);
    // thread-safe callable: with no backend on Linux listenerId is always 0, but
    // this covers the wrapper closure construction path; with a real Windows
    // backend registration succeeds and returns a positive id (Windows CI saw 1/2),
    // so assert according to each platform's actual semantics
#ifdef _WIN32
    EXPECT_GE(call(mod, "on_property_changed",
                   {ScriptValue::fromString("x"),
                    callable([](const std::vector<ScriptValue>&) { return ScriptValue::null(); }, true)}).asInt(), 1);
#else
    EXPECT_EQ(call(mod, "on_property_changed",
                   {ScriptValue::fromString("x"),
                    callable([](const std::vector<ScriptValue>&) { return ScriptValue::null(); }, true)}).asInt(), 0);
#endif

    // on_structure_changed has the same four branches (last threadSafe branch follows the platform semantics above)
    EXPECT_EQ(call(mod, "on_structure_changed", {ScriptValue::fromString("x")}).asInt(), 0);
    EXPECT_EQ(call(mod, "on_structure_changed",
                   {ScriptValue::fromString("x"), ScriptValue::fromInt(7)}).asInt(), 0);
    EXPECT_EQ(call(mod, "on_structure_changed",
                   {ScriptValue::fromString("x"),
                    callable([](const std::vector<ScriptValue>&) { return ScriptValue::null(); })}).asInt(), 0);
#ifdef _WIN32
    EXPECT_GE(call(mod, "on_structure_changed",
                   {ScriptValue::fromString("x"),
                    callable([](const std::vector<ScriptValue>&) { return ScriptValue::null(); }, true)}).asInt(), 1);
#else
    EXPECT_EQ(call(mod, "on_structure_changed",
                   {ScriptValue::fromString("x"),
                    callable([](const std::vector<ScriptValue>&) { return ScriptValue::null(); }, true)}).asInt(), 0);
#endif

    // remove_event_listener: no backend -> false; missing arg defaults to id=0 -> false
    EXPECT_EQ(call(mod, "remove_event_listener", {ScriptValue::fromInt(42)}).asBool(), false);
    EXPECT_EQ(call(mod, "remove_event_listener").asBool(), false);
}

// ========== bt: RUNNING/FAILURE mapping tick of an action callable + wait/status/remove ==========

TEST(BehaviorTreeModuleGlueTest, ActionCallableStatusMappingsAndMissingTree) {
    const auto mod = getModule("bt");
    ASSERT_EQ(mod.name, "bt");

    // bt.wait construction (previously zero coverage)
    const auto waitHandle = call(mod, "wait", {ScriptValue::fromInt(1)}).asInt();
    EXPECT_GT(waitHandle, 0);

    // cb returns "RUNNING" -> NodeStatus::RUNNING (previously zero coverage)
    ASSERT_TRUE(call(mod, "create", {ScriptValue::fromString("bt6_running")}).asBool());
    const auto runNode = call(mod, "action",
                              {ScriptValue::fromString("run_act"),
                               callable([](const std::vector<ScriptValue>&) {
                                   return ScriptValue::fromString("RUNNING");
                               })}).asInt();
    ASSERT_GT(runNode, 0);
    ASSERT_TRUE(call(mod, "setRoot", {ScriptValue::fromString("bt6_running"),
                                      ScriptValue::fromInt(runNode)}).asBool());
    EXPECT_EQ(call(mod, "tick", {ScriptValue::fromString("bt6_running")}).asString(), "RUNNING");

    // cb returns an unknown string -> NodeStatus::FAILURE (previously zero coverage)
    ASSERT_TRUE(call(mod, "create", {ScriptValue::fromString("bt6_garbage")}).asBool());
    const auto badNode = call(mod, "action",
                              {ScriptValue::fromString("bad_act"),
                               callable([](const std::vector<ScriptValue>&) {
                                   return ScriptValue::fromString("nonsense");
                               })}).asInt();
    ASSERT_GT(badNode, 0);
    ASSERT_TRUE(call(mod, "setRoot", {ScriptValue::fromString("bt6_garbage"),
                                      ScriptValue::fromInt(badNode)}).asBool());
    EXPECT_EQ(call(mod, "tick", {ScriptValue::fromString("bt6_garbage")}).asString(), "FAILURE");

    // bt.action with no callable -> handle 0
    EXPECT_EQ(call(mod, "action", {ScriptValue::fromString("no_cb")}).asInt(), 0);

    // tick on an unknown tree -> "FAILURE" (getTree failure default tail previously uncovered)
    EXPECT_EQ(call(mod, "tick", {ScriptValue::fromString("no_such_tree_bt6")}).asString(), "FAILURE");

    // bt.remove: safely returns null for an unknown tree too
    EXPECT_TRUE(call(mod, "remove", {ScriptValue::fromString("no_such_tree_bt6")}).isNull());

    call(mod, "remove", {ScriptValue::fromString("bt6_running")});
    call(mod, "remove", {ScriptValue::fromString("bt6_garbage")});
}

// ========== smarttrigger: setCheckInterval takes effect on an existing trigger (lines 147-148) ==========

TEST(SmartTriggerModuleGlueTest, SetCheckIntervalOnExistingTriggerSucceeds) {
    const auto mod = getModule("smarttrigger");
    ASSERT_EQ(mod.name, "smarttrigger");

    ASSERT_TRUE(call(mod, "create", {ScriptValue::fromString("sci6_trigger")}).asBool());
    // existing path -> true (previously only missing -> false was covered)
    EXPECT_EQ(call(mod, "setCheckInterval",
                   {ScriptValue::fromString("sci6_trigger"), ScriptValue::fromInt(250)}).asBool(), true);
    // missing-arg defense
    EXPECT_EQ(call(mod, "setCheckInterval", {ScriptValue::fromString("sci6_trigger")}).asBool(), false);
    // cleanup (remove reuses existing coverage)
    call(mod, "remove", {ScriptValue::fromString("sci6_trigger")});
    EXPECT_EQ(call(mod, "setCheckInterval",
                   {ScriptValue::fromString("sci6_trigger"), ScriptValue::fromInt(250)}).asBool(), false);
}

// ========== node: sendHeartbeat glue (line 327) ==========

TEST(NodeModuleGlueTest, SendHeartbeatReturnsNull) {
    const auto mod = getModule("node");
    ASSERT_EQ(mod.name, "node");

    std::unordered_map<std::string, ScriptValue> hb;
    hb["nodeId"] = ScriptValue::fromString("node-6");
    hb["version"] = ScriptValue::fromString("1.0.0");
    EXPECT_TRUE(call(mod, "sendHeartbeat", {ScriptValue::fromObject(std::move(hb))}).isNull());
    EXPECT_TRUE(call(mod, "sendHeartbeat").isNull()); // missing arg is also safe
}

// ========== ocr: recognize result object includes a text field (line 26) ==========

TEST(OcrModuleGlueTest, RecognizeResultIncludesTextField) {
    const auto mod = getModule("ocr");
    ASSERT_EQ(mod.name, "ocr");

    std::unordered_map<std::string, ScriptValue> region;
    region["x"] = ScriptValue::fromInt(0);
    region["y"] = ScriptValue::fromInt(0);
    region["width"] = ScriptValue::fromInt(8);
    region["height"] = ScriptValue::fromInt(8);
    const auto result = call(mod, "recognize", {ScriptValue::fromObject(std::move(region))});
    ASSERT_TRUE(result.isObject());
    ASSERT_NE(result.get("text"), nullptr); // text field construction line (stable in both stub and real implementations)
    EXPECT_TRUE(result.get("success") != nullptr);
}

// ========== uia: tree export (P3 "UI tree" item; degraded contract covered under the Linux stub) ==========

TEST(UiaModuleGlueTest, TreeRegisteredWithSignature) {
    const auto mod = getModule("uia");
    ASSERT_EQ(mod.name, "uia");
    const auto* fn = findFunction(mod, "tree");
    ASSERT_NE(fn, nullptr);
    EXPECT_NE(fn->signature.find("maxDepth"), std::string::npos);
}

TEST(UiaModuleGlueTest, TreeUnknownHandleReturnsNull) {
    // The element registry has no such handle: under the Linux stub the root
    // fallback to focus is also unavailable -> null; with a real Windows
    // backend the foreground-focus fallback can yield a real tree (2026-11-08
    // CI observed non-null), so only assert well-formedness
    const auto mod = getModule("uia");
    ASSERT_EQ(mod.name, "uia");
    std::unordered_map<std::string, ScriptValue> fake;
    fake["_handle"] = ScriptValue::fromInt(99999);
    const ScriptValue tree = call(mod, "tree", {ScriptValue::fromObject(std::move(fake))});
#ifdef _WIN32
    EXPECT_TRUE(tree.isNull() || tree.isObject());
#else
    EXPECT_TRUE(tree.isNull());
#endif
}

TEST(UiaModuleGlueTest, TreeReturnsNullWithoutBackend) {
#ifdef _WIN32
    // Windows has a real UIA backend, so tree() returns a real tree -- the "no
    // backend returns null" semantics hold only under the Linux stub (same
    // convention as AllFindFunctionsReturnNullWithoutBackend)
    GTEST_SKIP() << "UIA backend exists on Windows; null-return semantics are Linux-stub only";
#endif
    const auto mod = getModule("uia");
    ASSERT_EQ(mod.name, "uia");
    EXPECT_TRUE(call(mod, "tree").isNull());
    EXPECT_TRUE(call(mod, "tree", {ScriptValue::fromInt(3)}).isNull()); // first arg is a depth
    EXPECT_TRUE(call(mod, "tree", {ScriptValue::fromInt(0)}).isNull()); // still null after depth clamping (no backend)
}
