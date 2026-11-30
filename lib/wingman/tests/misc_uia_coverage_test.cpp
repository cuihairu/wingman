#include <gtest/gtest.h>
#include "wingman/script/module_registry.hpp"
#include "wingman/script/iscript_engine.hpp"
#include "wingman/event.hpp"

#include <string>
#include <vector>

using namespace wingman;
using namespace wingman::script;
using namespace wingman::script::modules;

// uia module coverage-gap supplement (2026-11-08 coverage closing): the find_*/
// from_*/tree lookup families and UIElement OO object methods previously had
// zero coverage. Lookup families return null/empty arrays in environments
// without a backend/window (module function bodies reach coverage directly);
// element OO methods are driven via a "fake _handle object" into
// uiaGetElement invalid handle -> null -> false/null branches (real-element
// paths are covered in ui_automation_test.cpp, the Windows CI session 0
// backend is actually usable). Event listener functions verify the
// non-thread-safe callable rejection branch (uia.error event + 0 return),
// without registering a real backend listener.

namespace {

ModuleDescriptor getModule(const std::string& name) {
    for (auto& mod : getAllModules()) {
        if (mod.name == name) return mod;
    }
    return {};
}

const ModuleDescriptor::FunctionEntry* findFunction(const ModuleDescriptor& mod,
                                                    const std::string& name) {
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
    return (*fn)(std::move(args));
}

// Fake element object: invalid handle makes uiaGetElement return null, driving the failure branch of the OO methods
ScriptValue fakeElement() {
    return ScriptValue::fromObject({{"_handle", ScriptValue::fromInt(999999)}});
}

// Windows has a system UIA backend (session 0 included): lookups/tree exports
// return real elements or fall back to the foreground focus, so the
// "no backend -> null" assertions hold only under the Linux stub (same
// #ifdef _WIN32 skip convention as misc_uia_node_coverage_test). With a
// backend present these assertions degrade to "no crash + well-formed",
// and the branch bodies still execute (Windows coverage convention).
#ifdef _WIN32
constexpr bool kUiaBackendPresent = true;
#else
constexpr bool kUiaBackendPresent = false;
#endif

// strict null with no backend; with a real backend, tolerate null or a real element object
void expectNullOrElement(const ScriptValue& v) {
    if (kUiaBackendPresent) {
        EXPECT_TRUE(v.isNull() || v.isObject());
    } else {
        EXPECT_TRUE(v.isNull());
    }
}

} // namespace

// ========== Lookup families: no-window environment returns null/empty arrays, module function bodies reach coverage ==========

TEST(UiaModuleCoverageTest, FindFamilyReturnsWithoutBackend) {
    ModuleDescriptor mod = getModule("uia");
    ASSERT_FALSE(mod.name.empty());

    // Lookups with a concrete non-existent name: guaranteed to miss even with a real backend -> strict null
    EXPECT_TRUE(call(mod, "find_by_name", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_by_id", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_all_by_control_type", {ScriptValue::fromInt(0)}).isArray());
    EXPECT_TRUE(call(mod, "find_button", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_edit", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_text", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_check_box", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_radio_button", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_combo_box", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_list", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_list_item", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_tree", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_tree_item", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_menu_item", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_hyperlink", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_image", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_slider", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_spinner", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_progress_bar", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_tab", {ScriptValue::fromString("no-such")}).isNull());
    EXPECT_TRUE(call(mod, "find_tab_item", {ScriptValue::fromString("no-such")}).isNull());

    // No-arg default branch (args.size()==0 uses default empty string): an
    // empty name can match any element with a real backend -> environment-tolerant
    expectNullOrElement(call(mod, "find_by_name"));
    expectNullOrElement(call(mod, "find_by_id"));
    EXPECT_TRUE(call(mod, "find_all_by_control_type").isArray());
}

// wait family: short timeout (50ms) bound polling; concrete non-existent names
// yield strict null, while empty selectors/broad roles can hit real elements
// with a real backend -> environment-tolerant
TEST(UiaModuleCoverageTest, WaitFamilyWithShortTimeout) {
    ModuleDescriptor mod = getModule("uia");
    ASSERT_FALSE(mod.name.empty());

    EXPECT_TRUE(call(mod, "wait_for_name",
                     {ScriptValue::fromString("no-such"), ScriptValue::fromInt(50)}).isNull());
    EXPECT_TRUE(call(mod, "wait_for_id",
                     {ScriptValue::fromString("no-such"), ScriptValue::fromInt(50)}).isNull());
    // role 0 can match some control class with a real backend -> tolerant
    expectNullOrElement(call(mod, "wait_for_role",
                             {ScriptValue::fromInt(0), ScriptValue::fromInt(50)}));
    // wait_for selector object with all fields (name absent -> strict null) +
    // non-object first arg (degrades to empty selector, can hit with a real
    // backend) + default timeout
    EXPECT_TRUE(call(mod, "wait_for", {
        ScriptValue::fromObject({
            {"name", ScriptValue::fromString("n")},
            {"id", ScriptValue::fromString("i")},
            {"className", ScriptValue::fromString("c")},
            {"role", ScriptValue::fromInt(1)},
            {"text", ScriptValue::fromString("t")},
        }),
        ScriptValue::fromInt(50),
    }).isNull());
    expectNullOrElement(call(mod, "wait_for",
                             {ScriptValue::fromString("not-object"), ScriptValue::fromInt(50)}));
    expectNullOrElement(call(mod, "wait_for", {ScriptValue::fromObject({})}));
}

TEST(UiaModuleCoverageTest, FromAndTreeBranches) {
    ModuleDescriptor mod = getModule("uia");
    ASSERT_FALSE(mod.name.empty());

    // from_foreground / from_point / from_window: no focus/invalid -> null; a real
    // backend may return real elements (session 0 focus availability drifts over time) -> tolerant
    expectNullOrElement(call(mod, "from_foreground"));
    expectNullOrElement(call(mod, "from_point", {ScriptValue::fromInt(10), ScriptValue::fromInt(10)}));
    expectNullOrElement(call(mod, "from_point")); // missing arg defaults to 0,0
    expectNullOrElement(call(mod, "from_window", {ScriptValue::fromInt(0)}));
    expectNullOrElement(call(mod, "from_window"));

    // tree branch matrix: integer first arg / null first arg / object with
    // _handle / object without / depth clamping. With a real backend, root
    // falls back to foreground focus and may yield a real tree -> tolerant
    expectNullOrElement(call(mod, "tree", {ScriptValue::fromInt(3)}));          // integer -> maxDepth=3
    expectNullOrElement(call(mod, "tree", {ScriptValue::fromInt(0)}));          // clamped to 1
    expectNullOrElement(call(mod, "tree", {ScriptValue::fromInt(99)}));         // clamped to 16
    expectNullOrElement(call(mod, "tree", {ScriptValue::null()}));              // non-object non-integer -> default 6
    expectNullOrElement(call(mod, "tree", {ScriptValue::null(), ScriptValue::fromInt(2)})); // args[1] depth
    expectNullOrElement(call(mod, "tree", {ScriptValue::fromObject({})}));      // object without _handle -> root uses focus
    expectNullOrElement(call(mod, "tree", {fakeElement(), ScriptValue::fromInt(4)})); // invalid handle -> root uses focus
    expectNullOrElement(call(mod, "tree"));                                     // no args
}

// ========== UIElement OO methods: read-only surface of a real element ==========
// Element OO method entries are created only by makeUiaElementObject (inside
// the module); tests cannot construct them by hand -- they must obtain a real
// element object through a module function (Windows session 0 UIA backend is
// available). Only read-only methods are called (no real UI actions such as
// click/set_value/expand, to avoid side effects on CI), asserting no-crash only.
// SKIP in environments with no backend/no enumerable elements (Linux
// headless): method-body coverage depends on the real-element path, which is
// complemented by the real-element cases in ui_automation_test.cpp.

TEST(UiaModuleCoverageTest, ElementReadOnlyMethodsOnRealElement) {
    ModuleDescriptor mod = getModule("uia");
    ASSERT_FALSE(mod.name.empty());

    ScriptValue el = call(mod, "from_foreground");
    if (el.isNull()) el = call(mod, "from_point", {ScriptValue::fromInt(0), ScriptValue::fromInt(0)});
    if (el.isNull()) el = call(mod, "from_window", {ScriptValue::fromInt(0)});
    if (el.isNull()) el = call(mod, "find_by_name", {ScriptValue::fromString("")});
    if (el.isNull()) GTEST_SKIP() << "no UIA element available in this environment";

    EXPECT_NO_THROW(el.get("get_info")->call({}));
    EXPECT_NO_THROW(el.get("get_value")->call({}));
    EXPECT_NO_THROW(el.get("get_children")->call({}));
    EXPECT_NO_THROW(el.get("get_parent")->call({}));
    EXPECT_NO_THROW(el.get("is_expanded")->call({}));
    EXPECT_NO_THROW(el.get("is_visible")->call({}));
    EXPECT_NO_THROW(el.get("is_enabled")->call({}));
    EXPECT_NO_THROW(el.get("is_checked")->call({}));
    EXPECT_NO_THROW(el.get("get_selection")->call({}));
}

// ========== Event listeners: argument/thread-safety gate branches ==========

TEST(UiaModuleCoverageTest, EventListenerRejectsBadArgsAndNonThreadSafeCallable) {
    ModuleDescriptor mod = getModule("uia");
    ASSERT_FALSE(mod.name.empty());

    // missing callback / non-callable -> 0
    EXPECT_EQ(call(mod, "on_property_changed", {ScriptValue::fromString("btn")}).asInt(), 0);
    EXPECT_EQ(call(mod, "on_property_changed",
                   {ScriptValue::fromString("btn"), ScriptValue::fromString("x")}).asInt(), 0);
    EXPECT_EQ(call(mod, "on_structure_changed", {ScriptValue::fromString("btn")}).asInt(), 0);

    // non-thread-safe callable -> uia.error event + 0 (gate rejection, backend untouched)
    std::string errorText;
    const uint64_t sub = EventHub::instance().subscribe("uia.error",
        [&](const EventMessage& msg) { errorText = msg.payload.value("error", ""); });
    ASSERT_NE(sub, 0u);
    ScriptValue nonTs = ScriptValue::fromCallable(
        [](const std::vector<ScriptValue>&) { return ScriptValue::null(); }, false);
    EXPECT_EQ(call(mod, "on_property_changed",
                   {ScriptValue::fromString("btn"), nonTs}).asInt(), 0);
    EXPECT_FALSE(errorText.empty());
    errorText.clear();
    EXPECT_EQ(call(mod, "on_structure_changed",
                   {ScriptValue::fromString("btn"), nonTs}).asInt(), 0);
    EXPECT_FALSE(errorText.empty());
    EventHub::instance().unsubscribe(sub);

    // A thread-safe callable registers a real backend listener (under Windows session 0
    // addPropertyChangedListener registers via RPC and the callback body fires only on real
    // property changes -- unreachable headless and carrying re-entrant registration hang risk),
    // so this branch is not covered here; registration/callback bodies are the responsibility
    // of ui_automation_test.cpp's real-element path.
    // remove_event_listener is idempotent false for an invalid id (missing arg uses id=0).
    EXPECT_FALSE(call(mod, "remove_event_listener",
                      {ScriptValue::fromInt(99999999)}).asBool());
    EXPECT_NO_THROW(call(mod, "remove_event_listener"));
}
