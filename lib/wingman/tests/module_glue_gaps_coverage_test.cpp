// Glue module coverage-gap supplement (2026-09-22 fifth coverage batch):
// filewatcher (29.4%), clipboard_module (29.5%), verification (64.4%),
// ml reachable error branches (66.3%), and the game_profile directory/template/
// JSON import-export/delete sections (64.0%).
// End-to-end principle: clipboard uses the real backend (ClipboardLockGuard
// serializes across processes; auto-skip if the probe fails); game_profile
// uses the GameProfileManager singleton + a temp directory for real
// scanning/import-export.
#include <gtest/gtest.h>

#include "clipboard_lock_guard.hpp"
#include "clipboard_poll.hpp"
#include "wingman/script/module_registry.hpp"
#include "wingman/clipboard.hpp"
#include "wingman/game_profile.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <system_error>
#include <thread>

// MSVC Debug CRT: ctype-family functions receiving negative values (UTF-8
// bytes via signed char) trigger a modal _CrtDbgReport assertion dialog by
// default, hanging the process forever in headless/unattended CI (sixth-batch
// Windows CI hung for 60 minutes until step timeout, see CHANGELOG fix).
// A static object redirects assertions to stderr/debugger output before main:
// assertions remain visible, the process continues, matching Linux behavior.
// This is a fallback; the product side already casts to unsigned char at all
// ctype call sites.
#if defined(_WIN32) && defined(_DEBUG)
#include <crtdbg.h>
namespace {
struct CrtAssertToStderr {
    CrtAssertToStderr() {
        _CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_DEBUG | _CRTDBG_MODE_FILE);
        _CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
        _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_DEBUG | _CRTDBG_MODE_FILE);
        _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
        _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_DEBUG | _CRTDBG_MODE_FILE);
        _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    }
};
const CrtAssertToStderr crtAssertToStderrInstance;
} // namespace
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

ModuleDescriptor getModule(const std::string& name) {
    for (auto& m : getAllModules()) {
        if (m.name == name) return m;
    }
    return {};
}

} // namespace

// ========== filewatcher: glue argument-validation branches (real FileWatcher backend, synced with real backend in batch B) ==========
// The fifth batch argued that "ScriptValue has no public Callable constructor
// and the watch success line is unreachable" -- that was wrong:
// iscript_engine.hpp provides ScriptValue::fromCallable(CallableFunc, bool
// threadSafe=false), so tests can construct callables directly (fixed in
// batch six). Synced with the real backend on 2026-10-09: validation branches
// are unchanged, while the success line changed from "stub always true" to
// "real directory -> registration ID".

TEST(FileWatcherModuleGlue, StubValidationBranches) {
    const auto mod = getModule("filewatcher");
    ASSERT_FALSE(mod.name.empty());

    // watch: path not a string / callable not callable -> 0
    ScriptValue notCallable = ScriptValue::fromBool(true);
    EXPECT_EQ(call(mod, "watch", {ScriptValue::fromInt(1), notCallable}).asBool(), false);
    EXPECT_EQ(call(mod, "watch", {ScriptValue::fromString("/tmp/x"), notCallable}).asBool(), false);
    // callback not thread-safe -> callableThreadSafe gate rejects -> 0
    ScriptValue unsafeCb = ScriptValue::fromCallable(
        [](const std::vector<ScriptValue>&) { return ScriptValue::null(); });
    EXPECT_EQ(call(mod, "watch", {ScriptValue::fromString("/tmp/x"), unsafeCb}).asInt(), 0);
    // missing-arg defense (batch-six fix of the out-of-bounds crash regression guard: the original implementation indexed args[1] raw)
    EXPECT_EQ(call(mod, "watch", {ScriptValue::fromString("/tmp/wg6_watch")}).asBool(), false);
    EXPECT_EQ(call(mod, "watch", {}).asBool(), false);

    // watch: real directory + thread-safe callable -> registration ID > 0 (success return line)
    std::error_code ec;
    const auto dir = std::filesystem::temp_directory_path() /
        ("wmglue_" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir, ec);
    ASSERT_FALSE(ec);
    ScriptValue cb = ScriptValue::fromCallable(
        [](const std::vector<ScriptValue>&) { return ScriptValue::null(); }, true);
    const ScriptValue wid = call(mod, "watch", {ScriptValue::fromString(dir.string()), cb});
    EXPECT_GT(wid.asInt(), 0) << "watch on a real directory should return a registration ID";
    EXPECT_TRUE(call(mod, "isWatching", {ScriptValue::fromString(dir.string())}).asBool());

    // unwatch: unknown path false / non-string false / missing arg false / watched path true
    EXPECT_EQ(call(mod, "unwatch", {ScriptValue::fromString("/tmp/x")}).asBool(), false);
    EXPECT_EQ(call(mod, "unwatch", {ScriptValue::fromInt(2)}).asBool(), false);
    EXPECT_EQ(call(mod, "unwatch", {}).asBool(), false);
    EXPECT_EQ(call(mod, "unwatch", {ScriptValue::fromString(dir.string())}).asBool(), true);
    EXPECT_FALSE(call(mod, "isWatching", {ScriptValue::fromString(dir.string())}).asBool());

    EXPECT_TRUE(call(mod, "unwatchAll").isNull());

    EXPECT_EQ(call(mod, "isWatching", {ScriptValue::fromInt(3)}).asBool(), false);
    EXPECT_EQ(call(mod, "isWatching", {}).asBool(), false);

    const auto paths = call(mod, "getWatchedPaths");
    EXPECT_TRUE(paths.isArray());
    EXPECT_EQ(paths.arrayVal.size(), 0u);

    std::filesystem::remove_all(dir, ec);
}

// ========== clipboard: glue calls the Clipboard static interface directly ==========

class ClipboardModuleGlue : public ::testing::Test {
protected:
    void SetUp() override {
        mod_ = getModule("clipboard");
        ASSERT_FALSE(mod_.name.empty());
        // backend availability probe: skip when the OS denies / no X (environment issue); semantics aligned with ClipboardTest
        if (!Clipboard::setText("wingman-clipboard-module-probe")) {
            GTEST_SKIP() << "Clipboard unavailable — skipping";
        }
    }

    ModuleDescriptor mod_;
    ClipboardLockGuard lock_; // lock covers the SetUp probe -> whole test body

    // same as clipboard_test.cpp: reading back an X11 selection after writing
    // has an async window (under a high-load full run it may read back stale
    // content); polling helper in clipboard_poll.hpp
    std::string glueSetTextAndGet(const std::string& text) {
        EXPECT_EQ(call(mod_, "setText", {ScriptValue::fromString(text)}).asBool(), true);
        return clipboard_test::waitFor(
            [this, &text] { return call(mod_, "getText").asString() == text; })
            ? text : call(mod_, "getText").asString();
    }
};

TEST_F(ClipboardModuleGlue, TextRoundtripAndClear) {
    EXPECT_EQ(glueSetTextAndGet("glue-文本"), "glue-文本"); // i18n-keep
    EXPECT_EQ(call(mod_, "hasText").asBool(), true);
    EXPECT_EQ(call(mod_, "isEmpty").asBool(), false);

    call(mod_, "clear");
    // clear -> new xclip takes ownership asynchronously (same as above); poll until the empty state takes effect
    EXPECT_TRUE(clipboard_test::waitFor(
        [this] { return call(mod_, "isEmpty").asBool(); }));
    EXPECT_EQ(call(mod_, "hasText").asBool(), false);
}

TEST_F(ClipboardModuleGlue, HtmlImageAndFilesBehavior) {
    // HTML/image channels depend on backend capabilities; assert interface
    // self-consistency rather than concrete values. getHTML readback goes
    // through the same X11 async window, so poll (like glueSetTextAndGet)
    const auto setHtml = call(mod_, "setHTML", {ScriptValue::fromString("<b>x</b>")});
    EXPECT_TRUE(setHtml.isBool());
    if (setHtml.asBool()) {
        EXPECT_TRUE(clipboard_test::waitFor(
            [this] { return call(mod_, "getHTML").asString() == "<b>x</b>"; }));
        EXPECT_EQ(call(mod_, "getHTML").asString(), "<b>x</b>");
        EXPECT_EQ(call(mod_, "hasHTML").asBool(), true);
    }

    // setImage invalid-argument defense (non-string / non-int) -> false
    EXPECT_EQ(call(mod_, "setImage", {ScriptValue::fromInt(1),
                                      ScriptValue::fromInt(2),
                                      ScriptValue::fromInt(2)}).asBool(), false);
    EXPECT_EQ(call(mod_, "setImage", {ScriptValue::fromString("ab"),
                                      ScriptValue::fromString("2"),
                                      ScriptValue::fromInt(2)}).asBool(), false);
    // The image channel depends on backend capabilities: X11/xclip cannot write
    // images (always false), while the Windows CF_DIB backend can really write
    // ("ab" = 4 bytes, exactly a valid 2x2 BGRA size. Hard-coding X11 behavior
    // broke Windows CI in batch five; batch six changed to platform-agnostic
    // self-consistency assertions).
    // Interface self-consistency: write success <-> hasImage true <-> getImage
    // non-null; on failure all three are consistently the reverse.
    const bool imageSet = call(mod_, "setImage", {ScriptValue::fromString("ab"),
                                                  ScriptValue::fromInt(2),
                                                  ScriptValue::fromInt(2)}).asBool();
    EXPECT_EQ(imageSet, call(mod_, "hasImage").asBool());
    EXPECT_EQ(imageSet, !call(mod_, "getImage").isNull());

    // setFiles with mixed argument shapes: strings, strings inside arrays,
    // non-string items ignored. Readback after writing is also in the xclip
    // async ownership window (see above), so poll for the terminal state
    // before asserting -- batch five read back directly at t=0 and under
    // high suite load occasionally hit stale owner residue (getFiles returned
    // one old line / hasFiles stayed true after clear), a false red seen once
    // in the 2026-09-30 gate load 68-104; closed out together with
    // ClipboardTest.IsEmpty
    EXPECT_EQ(call(mod_, "setFiles", {
                  ScriptValue::fromString("/tmp/a.txt"),
                  ScriptValue::fromArray({ScriptValue::fromString("/tmp/b.txt"),
                                          ScriptValue::fromInt(9)}),
                  ScriptValue::fromInt(7)}).asBool(), true);
    EXPECT_TRUE(clipboard_test::waitFor([this] {
        const auto f = call(mod_, "getFiles");
        return f.isArray() && f.arrayVal.size() == 2u &&
               f.arrayVal[0].asString() == "/tmp/a.txt" &&
               f.arrayVal[1].asString() == "/tmp/b.txt";
    }));
    const auto files = call(mod_, "getFiles");
    ASSERT_TRUE(files.isArray());
    ASSERT_EQ(files.arrayVal.size(), 2u);
    EXPECT_EQ(files.arrayVal[0].asString(), "/tmp/a.txt");
    EXPECT_EQ(files.arrayVal[1].asString(), "/tmp/b.txt");
    EXPECT_EQ(call(mod_, "hasFiles").asBool(), true);

    call(mod_, "clear");
    // clear -> new xclip takes ownership asynchronously (same as above); poll positively until the empty state takes effect
    EXPECT_TRUE(clipboard_test::waitFor([this] { return !call(mod_, "hasFiles").asBool(); }));
    EXPECT_EQ(call(mod_, "hasFiles").asBool(), false);
}

// ========== verification: TOTP validation chain ==========

TEST(VerificationModuleGlue, TotpValidatesSecretFormat) {
    const auto mod = getModule("verification");
    ASSERT_FALSE(mod.name.empty());

    // no args / non-string -> ""
    EXPECT_EQ(call(mod, "totp").asString(), "");
    EXPECT_EQ(call(mod, "totp", {ScriptValue::fromInt(42)}).asString(), "");
    // too short / empty secret -> ""
    EXPECT_EQ(call(mod, "totp", {ScriptValue::fromString("SHORT")}).asString(), "");
    EXPECT_EQ(call(mod, "totp", {ScriptValue::fromString("")}).asString(), "");
    // contains non-Base32 characters (0/1/lowercase) -> ""
    EXPECT_EQ(call(mod, "totp", {ScriptValue::fromString("ABCDEFGHIJKLMNOP01")}).asString(), "");
    EXPECT_EQ(call(mod, "totp", {ScriptValue::fromString("ABCDEFghijklmnop")}).asString(), "");

    // valid Base32 (32 chars) -> digits positions are all numeric
    const std::string secret = "JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP";
    const auto code = call(mod, "totp", {ScriptValue::fromString(secret)});
    // asString() returns by value: assign to a local first so begin/end iterators pair the same buffer
    const std::string codeStr = code.asString();
    EXPECT_EQ(codeStr.size(), 6u);
    EXPECT_TRUE(std::all_of(codeStr.begin(), codeStr.end(),
                            [](char c) { return c >= '0' && c <= '9'; }));

    // custom digits/period
    const auto code8 = call(mod, "totp", {ScriptValue::fromString(secret),
                                          ScriptValue::fromInt(8),
                                          ScriptValue::fromInt(60)});
    EXPECT_EQ(code8.asString().size(), 8u);
}

TEST(VerificationModuleGlue, VerifyAcceptsOwnCodeAndRejectsBad) {
    const auto mod = getModule("verification");
    const std::string secret = "JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP";

    // too few args / invalid secret / empty code -> false
    EXPECT_EQ(call(mod, "verify", {ScriptValue::fromString(secret)}).asBool(), false);
    EXPECT_EQ(call(mod, "verify", {ScriptValue::fromInt(1),
                                   ScriptValue::fromString("123456")}).asBool(), false);
    EXPECT_EQ(call(mod, "verify", {ScriptValue::fromString("SHORT"),
                                   ScriptValue::fromString("123456")}).asBool(), false);
    EXPECT_EQ(call(mod, "verify", {ScriptValue::fromString(secret),
                                   ScriptValue::fromString("")}).asBool(), false);
    EXPECT_EQ(call(mod, "verify", {ScriptValue::fromString("ABCDEFGHIJKLMNOP01"),
                                   ScriptValue::fromString("123456")}).asBool(), false);

    // self-generated: a code from totp verifies immediately (window=1)
    const auto code = call(mod, "totp", {ScriptValue::fromString(secret)}).asString();
    EXPECT_EQ(call(mod, "verify", {ScriptValue::fromString(secret),
                                   ScriptValue::fromString(code)}).asBool(), true);
    // wrong code -> false
    EXPECT_EQ(call(mod, "verify", {ScriptValue::fromString(secret),
                                   ScriptValue::fromString("000000")}).asBool(), false);
}

TEST(VerificationModuleGlue, RemainingSecondsBounded) {
    const auto mod = getModule("verification");
    EXPECT_GT(call(mod, "remaining").asInt(), 0);
    EXPECT_LE(call(mod, "remaining").asInt(), 30);
    const auto r = call(mod, "remaining", {ScriptValue::fromInt(120)});
    EXPECT_GT(r.asInt(), 0);
    EXPECT_LE(r.asInt(), 120);
}

// ========== ml: error branches reachable under the stub backend ==========
// The real model paths (load success / ioInfoToArray / run success) depend on
// WINGMAN_ENABLE_ML and real onnx models -- the CI environment is ml_stub, so
// that half is documented but not forced.

TEST(MlModuleGlue, StubBackendErrorBranches) {
    const auto mod = getModule("ml");
    ASSERT_FALSE(mod.name.empty());

    // stub backend loadModel always fails -> nil
    EXPECT_TRUE(call(mod, "loadModel", {ScriptValue::fromString("/nonexistent/model.onnx")}).isNull());

    // unload / isLoaded: unknown id and missing args
    EXPECT_EQ(call(mod, "unload", {ScriptValue::fromString("ml-nope")}).asBool(), false);
    EXPECT_EQ(call(mod, "unload").asBool(), false);
    EXPECT_EQ(call(mod, "isLoaded", {ScriptValue::fromString("ml-nope")}).asBool(), false);
    EXPECT_EQ(call(mod, "isLoaded").asBool(), false);

    // inputs / outputs: unknown id and missing arg -> empty array
    EXPECT_EQ(call(mod, "inputs", {ScriptValue::fromString("ml-nope")}).arrayVal.size(), 0u);
    EXPECT_EQ(call(mod, "outputs", {ScriptValue::fromString("ml-nope")}).arrayVal.size(), 0u);
    EXPECT_EQ(call(mod, "inputs").arrayVal.size(), 0u);

    // run: too few args -> usage fail
    const auto usage = call(mod, "run", {ScriptValue::fromString("ml-nope")});
    ASSERT_NE(usage.get("success"), nullptr);
    EXPECT_EQ(usage.get("success")->asBool(), false);
    EXPECT_NE(usage.get("error")->asString().find("usage"), std::string::npos);

    // run: tensor missing name -> fail
    const auto noName = call(mod, "run", {ScriptValue::fromString("ml-nope"),
        ScriptValue::fromArray({ScriptValue::fromObject({
            {"data", ScriptValue::fromArray({ScriptValue::fromFloat(1.0)})}
        })})});
    EXPECT_EQ(noName.get("success")->asBool(), false);
    EXPECT_NE(noName.get("error")->asString().find("name"), std::string::npos);

    // run: empty inputs passes parsing -> model not found fail; contract: empty outputs array + timeMs 0
    const auto notFound = call(mod, "run", {ScriptValue::fromString("ml-nope"),
                                            ScriptValue::fromArray({})});
    EXPECT_EQ(notFound.get("success")->asBool(), false);
    EXPECT_NE(notFound.get("error")->asString().find("model not found"), std::string::npos);
    EXPECT_EQ(notFound.get("outputs")->arrayVal.size(), 0u);
    EXPECT_EQ(notFound.get("timeMs")->asFloat(), 0.0);
}

// ========== game_profile: directory/template/JSON import-export/delete sections ==========

class GameProfileModuleGlue : public ::testing::Test {
protected:
    void SetUp() override {
        mod_ = getModule("gameprofile");
        ASSERT_FALSE(mod_.name.empty());
        origDir_ = call(mod_, "getProfilesDirectory").asString();
        // random_device is process-unique (same as storage_test): the 3 fixture
        // cases each take their own process under ctest --parallel, so a fixed
        // directory name would let SetUp's remove_all delete the directory
        // another case just created
        dir_ = std::filesystem::temp_directory_path() /
            ("wingman_gp_glue_profiles_" + std::to_string(std::random_device{}()));
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);
        std::filesystem::create_directories(dir_);
        call(mod_, "setProfilesDirectory", {ScriptValue::fromString(dir_.string())});
    }
    void TearDown() override {
        call(mod_, "setProfilesDirectory", {ScriptValue::fromString(origDir_)});
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);
    }

    ModuleDescriptor mod_;
    std::filesystem::path dir_;
    std::string origDir_;
};

TEST_F(GameProfileModuleGlue, DirectoryAndScan) {
    EXPECT_EQ(call(mod_, "getProfilesDirectory").asString(), dir_.string());
    EXPECT_EQ(call(mod_, "scan").asBool(), true);
}

TEST_F(GameProfileModuleGlue, CreateTemplateAndDelete) {
    const auto created = call(mod_, "createTemplate", {ScriptValue::fromString("胶水游戏")}); // i18n-keep
    ASSERT_TRUE(created.isArray());
    ASSERT_EQ(created.arrayVal.size(), 2u);
    const std::string id = created.arrayVal[0].asString();
    EXPECT_FALSE(id.empty());
    EXPECT_EQ(created.arrayVal[1].asString(), "胶水游戏"); // i18n-keep

    // template persisted on disk: still retrievable after scan
    call(mod_, "scan");
    const auto got = call(mod_, "get", {ScriptValue::fromString(id)});
    EXPECT_FALSE(got.isNull()) << "template should persist after scan";

    // creating with an empty name fails -> null
    EXPECT_TRUE(call(mod_, "createTemplate", {ScriptValue::fromString("")}).isNull());

    EXPECT_EQ(call(mod_, "delete", {ScriptValue::fromString(id)}).asBool(), true);
    EXPECT_EQ(call(mod_, "delete", {ScriptValue::fromString(id)}).asBool(), false);
    EXPECT_EQ(call(mod_, "delete", {ScriptValue::fromString("nope")}).asBool(), false);
}

TEST_F(GameProfileModuleGlue, ExportImportJsonRoundtrip) {
    const auto created = call(mod_, "createTemplate", {ScriptValue::fromString("JsonGame")});
    ASSERT_TRUE(created.isArray());
    const std::string id = created.arrayVal[0].asString();

    const auto json = call(mod_, "exportJson", {ScriptValue::fromString(id)});
    EXPECT_FALSE(json.asString().empty());

    // import a copy with an overridden id
    EXPECT_EQ(call(mod_, "importJson", {json,
                                        ScriptValue::fromString("glue_copy")}).asBool(), true);
    EXPECT_EQ(call(mod_, "importJson", {ScriptValue::fromString("{invalid"),
                                        ScriptValue::fromString("x")}).asBool(), false);

    // exporting an unknown id yields an empty string
    EXPECT_EQ(call(mod_, "exportJson", {ScriptValue::fromString("nope")}).asString(), "");

    // package export: unknown id -> false
    const auto pkg = dir_ / "nope.zip";
    EXPECT_EQ(call(mod_, "exportPackage", {ScriptValue::fromString("nope"),
                                           ScriptValue::fromString(pkg.string())}).asBool(), false);
}
