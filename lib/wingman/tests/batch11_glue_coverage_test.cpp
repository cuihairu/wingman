// Batch 11 glue coverage tests: team empty state before first join, macro
// module full family (lazy default instance), task async timeout/cancel/cleanup
// and defenses, inbox report parameter variants, Bitmap BMP parsing tolerance
// and save failure branches, Screen static bounds query.
//
// The team empty-state test requires that no default client has yet been created
// by joinTeam in this process (TeamManager is a process-level singleton; once a
// client is created it cannot be removed). gtest in a single process runs in
// registration order rather than suite-name alphabetical order, and this file is
// registered late in CMake target_sources, so in a full run the empty-state
// precondition necessarily fails — the test checks the precondition via whether
// teamId is empty and GTEST_SKIPs explicitly when it does not hold; under the
// ctest one-process-per-test mode (gtest_discover_tests) and single-test
// gtest_filter runs the precondition holds and the full assertions execute —
// both run styles are valid.
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <sys/stat.h>
#include <thread>
#include <vector>

#include "script/modules/macro_module.hpp" // cleanupMacroModule (the public header only has setGlobalRecorder)
#include "wingman/screen.hpp"
#include "wingman/script/module_registry.hpp"
#include "wingman/script/iscript_engine.hpp"

using namespace wingman;
using namespace wingman::script;
using namespace wingman::script::modules;

namespace fs = std::filesystem;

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
    return (*fn)(std::move(args));
}

ScriptValue callable(ScriptValue::CallableFunc fn, bool threadSafe = false) {
    return ScriptValue::fromCallable(std::move(fn), threadSafe);
}

// Hand-assemble BMP file bytes following the pack(1) BMP layout (screen.cpp's
// manual parsing branch only compiles in a no-vision build and its internal
// structs cannot be referenced from tests, so we build it byte by byte)
std::vector<uint8_t> makeBmpBytes(int width, int height, uint16_t bitCount,
                                  bool badSignature = false, bool badPlanes = false,
                                  bool badBitCount = false, size_t truncatePixelsTo = SIZE_MAX) {
    const uint32_t bytesPerPixel = bitCount / 8;
    const uint32_t rowStride = ((static_cast<uint32_t>(width) * bytesPerPixel) + 3u) & ~3u;
    const uint32_t imageSize = rowStride * static_cast<uint32_t>(height);
    constexpr uint32_t kPixelOffset = 14 + 40;
    const uint32_t fileSize = kPixelOffset + imageSize;

    std::vector<uint8_t> bytes;
    bytes.reserve(fileSize);

    auto put16 = [&bytes](uint16_t v) {
        bytes.push_back(static_cast<uint8_t>(v & 0xFF));
        bytes.push_back(static_cast<uint8_t>(v >> 8));
    };
    auto put32 = [&bytes](uint32_t v) {
        for (int i = 0; i < 4; ++i) bytes.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
    };

    // BmpFileHeader (14B)
    put16(badSignature ? 0x5858 : 0x4D42); // 'BM'; the bad-signature variant uses 'XX'
    put32(fileSize);
    put16(0);
    put16(0);
    put32(kPixelOffset);
    // BmpInfoHeader (40B)
    put32(40);              // headerSize
    put32(static_cast<uint32_t>(width));
    put32(static_cast<uint32_t>(height));
    put16(badPlanes ? 2 : 1);
    put16(badBitCount ? 16 : bitCount);
    put32(0);               // compression = RGB
    put32(imageSize);
    put32(0); put32(0);     // pixel density
    put32(0); put32(0);     // palette
    // Pixel data (may be truncated)
    const size_t pixelBytes = imageSize < truncatePixelsTo ? imageSize : truncatePixelsTo;
    for (size_t i = 0; i < pixelBytes; ++i) bytes.push_back(static_cast<uint8_t>(i & 0xFF));
    return bytes;
}

void writeBytes(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::ofstream file(path, std::ios::binary);
    ASSERT_TRUE(file.is_open()) << path;
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    ASSERT_TRUE(file.good()) << path;
}

} // anonymous namespace

// ========== team: full empty-state queries while no client 1 exists in-process ==========

TEST(A11Batch11GlueTest, TeamEmptyStateQueriesBeforeFirstJoin) {
    const auto mod = getModule("team");
    ASSERT_EQ(mod.name, "team");

    // Precondition check: in a single-process full run, an earlier suite has
    // already created the default client (the TeamManager process-level
    // singleton cannot be destroyed) and the empty-state branches are
    // unreachable — skip explicitly rather than reporting a false failure
    const nlohmann::json precheck = nlohmann::json::parse(call(mod, "getTeamStatus").asString());
    if (!precheck["teamId"].get<std::string>().empty()) {
        GTEST_SKIP() << "team client already created by earlier suite in this process";
    }

    // getTeamStatus with an empty client -> assembles the idle JSON (previously
    // 490-497 was never reached: existing tests all joinTeam before querying)
    const auto status = call(mod, "getTeamStatus");
    ASSERT_TRUE(status.isString());
    const nlohmann::json parsed = nlohmann::json::parse(status.asString());
    EXPECT_EQ(parsed["teamId"].get<std::string>(), "");
    EXPECT_EQ(parsed["leaderId"].get<std::string>(), "");
    EXPECT_TRUE(parsed["members"].is_array());
    EXPECT_TRUE(parsed["members"].empty());
    EXPECT_EQ(parsed["state"].get<std::string>(), "idle");
    EXPECT_EQ(parsed["lastUpdate"], 0);

    EXPECT_EQ(call(mod, "isJoined").asBool(), false);
    EXPECT_EQ(call(mod, "getMemberId").asString(), "");
    // When not joined, leaveTeam takes the missing-client branch and returns false
    EXPECT_EQ(call(mod, "leaveTeam").asBool(), false);
}

// ========== macro: full family of the lazy default instance when nothing is injected ==========

TEST(A11Batch11GlueTest, MacroModuleFullFamilyViaLazyDefault) {
    const auto mod = getModule("macro");
    ASSERT_EQ(mod.name, "macro");

    // Explicitly clear the injected pointer (34-36) to confirm the lazy default
    // instance path is taken afterwards
    setGlobalRecorder(nullptr);

    // Paths use the platform temp directory: /tmp does not exist on Windows and
    // saveToJSON fails at file open returning false (measured on Windows CI);
    // fixed filenames are self-cleaned within the process
    const std::string jsonPath = (fs::temp_directory_path() / "batch11_macro_events.json").string();
    const std::string luaPath = (fs::temp_directory_path() / "batch11_macro_events.lua").string();

    // Exporting an empty event list succeeds in both formats (97/103)
    EXPECT_EQ(call(mod, "saveToJSON", {ScriptValue::fromString(jsonPath)}).asBool(), true);
    EXPECT_EQ(call(mod, "saveToLua", {ScriptValue::fromString(luaPath)}).asBool(), true);
    // Round-trip load of the valid file just exported (the 109 success branch)
    EXPECT_EQ(call(mod, "loadFromJSON", {ScriptValue::fromString(jsonPath)}).asBool(), true);
    EXPECT_EQ(call(mod, "loadFromJSON", {ScriptValue::fromString(
        (fs::temp_directory_path() / "batch11_no_such.json").string())}).asBool(), false);
    std::remove(jsonPath.c_str());
    std::remove(luaPath.c_str());

    // State machine family (with Xvfb, start really turns on XRecord; without X
    // it safely returns false — never assert the start return value in either
    // environment)
    call(mod, "start");
    EXPECT_EQ(call(mod, "isRecording").isBool(), true);
    call(mod, "pause");
    EXPECT_EQ(call(mod, "isPaused").isBool(), true);
    call(mod, "resume");
    call(mod, "stop");
    call(mod, "clear");
    EXPECT_EQ(call(mod, "getEventCount").asInt(), 0);

    const auto status = call(mod, "status");
    ASSERT_TRUE(status.isObject());
    EXPECT_NE(status.get("recording"), nullptr);
    EXPECT_NE(status.get("paused"), nullptr);
    EXPECT_NE(status.get("eventCount"), nullptr);

    // Playback of an empty event list completes immediately (117's return true)
    EXPECT_EQ(call(mod, "playback", {ScriptValue::fromInt(100), ScriptValue::fromInt(1)}).asBool(), true);

    cleanupMacroModule(); // release the lazy default instance, avoiding XRecord thread residue across tests
}

// ========== task: async timeout/cancel/cleanup and missing-argument defenses ==========

TEST(A11Batch11GlueTest, TaskAsyncTimeoutCancelCleanupAndDefenses) {
    const auto mod = getModule("task");
    ASSERT_EQ(mod.name, "task");

    // Missing-argument defenses (489/495/501/508/514)
    EXPECT_EQ(call(mod, "cancel").asBool(), false);
    EXPECT_EQ(call(mod, "status").asString(), "failed");
    EXPECT_EQ(call(mod, "wait").asBool(), false);
    EXPECT_TRUE(call(mod, "result").isNull());
    EXPECT_EQ(call(mod, "error").asString(), "Task not found");
    // work that is not callable (444-446)
    EXPECT_EQ(call(mod, "submit", {ScriptValue::fromString("nope")}).asBool(), false);

    // A synchronous task (async defaults to false, 306-308 blocking execution)
    // stays in the map after completion, and retry resubmits by id successfully
    // (359-374). Must run before any async submission: the cleanup at async
    // worker epilogue erases already-terminal synchronous tasks too, at which
    // point retry only gets false
    const auto syncId = call(mod, "submit", {callable(
        [](const std::vector<ScriptValue>&) { return ScriptValue::fromInt(1); }, true)});
    ASSERT_TRUE(syncId.isString());
    EXPECT_EQ(call(mod, "retry", {syncId}).asBool(), true);

    const auto asyncOpt = [](int timeoutMs) {
        return ScriptValue::fromObject({{"async", ScriptValue::fromBool(true)},
                                        {"timeoutMs", ScriptValue::fromInt(timeoutMs)}});
    };
    // work sleeps 500ms: leaves a wide window for immediate post-submit queries /
    // cancel / wait timeout, while keeping all these checkpoints before the
    // worker epilogue (execute returns -> cleanupFinishedTasks erases the task) —
    // terminal tasks are removed immediately, so a later status only gets "failed"
    const auto sleepyWork = [](const std::vector<ScriptValue>&) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        return ScriptValue::fromString("done");
    };

    // Query while running (glue 496 happy path) -> pending/running; then cancel:
    // Task::cancel sets canceled (149-158), and the loop-top epilogue runs after
    // work returns (87-92)
    const auto cancelId = call(mod, "submit", {callable(sleepyWork, true), asyncOpt(0)});
    ASSERT_TRUE(cancelId.isString());
    const std::string earlyStatus = call(mod, "status", {cancelId}).asString();
    EXPECT_TRUE(earlyStatus == "pending" || earlyStatus == "running") << earlyStatus;
    std::this_thread::sleep_for(std::chrono::milliseconds(50)); // let the worker enter work
    EXPECT_EQ(call(mod, "cancel", {cancelId}).asBool(), true);
    EXPECT_EQ(call(mod, "wait", {cancelId, ScriptValue::fromInt(5000)}).asBool(), true);
    // wait returns (~50ms), well before execute returns (~500ms), so the task is still in the map
    EXPECT_EQ(call(mod, "status", {cancelId}).asString(), "canceled");

    // Task timeout: timeoutMs=100 < work's 500ms, timeoutThread sets timeout
    // (79-81). The glue wait uses a 200ms deadline — waking before wait's own
    // timeout, covering both state-setting paths converging to the same place;
    // the wait return value is not asserted (under extreme load it may take the
    // wait-timeout branch and return false)
    const auto timeoutId = call(mod, "submit", {callable(sleepyWork, true), asyncOpt(100)});
    ASSERT_TRUE(timeoutId.isString());
    call(mod, "wait", {timeoutId, ScriptValue::fromInt(200)});
    EXPECT_EQ(call(mod, "status", {timeoutId}).asString(), "timeout");

    // wait's own timeout: deadline hits first -> wait sets timeout and emits
    // (187-211); the task is still in the map (work has not returned), so error
    // is an empty string rather than "Task not found"
    const auto waitId = call(mod, "submit", {callable(sleepyWork, true), asyncOpt(0)});
    EXPECT_EQ(call(mod, "wait", {waitId, ScriptValue::fromInt(100)}).asBool(), false);
    EXPECT_NE(call(mod, "error", {waitId}).asString(), "Task not found");

    // Both paths of cleanupFinishedTasks: fast finishes in microseconds -> by the
    // time its worker epilogue triggers cleanup, slow is still running (non-terminal
    // takes the ++it skip branch), and fast itself is erased immediately
    // (self-erase semantics: a later status query on an unknown id falls back to
    // "failed")
    const auto slowId = call(mod, "submit", {callable(sleepyWork, true), asyncOpt(0)});
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const auto fastId = call(mod, "submit", {callable(
        [](const std::vector<ScriptValue>&) { return ScriptValue::fromInt(1); }, true),
        asyncOpt(0)});
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(call(mod, "status", {fastId}).asString(), "failed");
    // slow's wait is woken promptly by the notify set by succeeded (returns true
    // in ~500ms; without the notify it would sleep through the whole deadline)
    const bool slowWait = call(mod, "wait", {slowId, ScriptValue::fromInt(5000)}).asBool();
    EXPECT_TRUE(slowWait);
    // When wait returns, the worker may still be in its emitEvent epilogue; verify the self-erase shortly after
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(call(mod, "status", {slowId}).asString(), "failed");

    // metadata given a callable -> toJson falls into the default branch (431-432,
    // triggered at submit); the task itself finishes in microseconds and is erased
    // immediately, so wait is not asserted
    call(mod, "submit", {callable(
        [](const std::vector<ScriptValue>&) { return ScriptValue::fromInt(1); }, true),
        ScriptValue::fromObject({{"async", ScriptValue::fromBool(true)},
                                 {"metadata", callable(
                                     [](const std::vector<ScriptValue>&) { return ScriptValue::null(); })}})});
}

// ========== task: cancel/timeout early-exit checks in the retry gap (execute loop top) ==========

TEST(A11Batch11GlueTest, TaskRetryGapCancelAndTimeoutDetection) {
    const auto mod = getModule("task");
    ASSERT_EQ(mod.name, "task");

    // work throws on the first round -> catch counts it into attempts (130-137)
    // -> backoff sleep -> the loop-top isCanceled()/status()==timeout check hits
    // the early exit (90-100). One task per branch; the exception propagates via
    // the glue callableVal straight into Task::execute's catch
    const auto failingWork = callable([](const std::vector<ScriptValue>&) -> ScriptValue {
        throw std::runtime_error("batch11 retry-gap probe");
    }, true);
    const auto retryOpt = [](int backoffMs, int timeoutMs) {
        return ScriptValue::fromObject({{"async", ScriptValue::fromBool(true)},
                                        {"maxRetries", ScriptValue::fromInt(1)},
                                        {"backoffMs", ScriptValue::fromInt(backoffMs)},
                                        {"timeoutMs", ScriptValue::fromInt(timeoutMs)}});
    };

    // cancel branch: cancel during the 400ms backoff (~100ms in) -> loop-top isCanceled
    const auto cancelId = call(mod, "submit", {failingWork, retryOpt(400, 0)});
    ASSERT_TRUE(cancelId.isString());
    std::this_thread::sleep_for(std::chrono::milliseconds(100)); // first-round failure is already in backoff
    EXPECT_EQ(call(mod, "cancel", {cancelId}).asBool(), true);
    EXPECT_EQ(call(mod, "wait", {cancelId, ScriptValue::fromInt(5000)}).asBool(), true);
    EXPECT_EQ(call(mod, "status", {cancelId}).asString(), "canceled");

    // timeout branch: during the 500ms backoff, timeoutMs=100 makes timeoutThread
    // set the state -> loop-top status()==timeout early exit; after wait wakes,
    // the terminal state is timeout (queried in the window before self-erase;
    // after the generous sleep, only assert not-running)
    const auto timeoutId = call(mod, "submit", {failingWork, retryOpt(500, 100)});
    ASSERT_TRUE(timeoutId.isString());
    EXPECT_EQ(call(mod, "wait", {timeoutId, ScriptValue::fromInt(5000)}).asBool(), true);
    const std::string timeoutStatus = call(mod, "status", {timeoutId}).asString();
    EXPECT_TRUE(timeoutStatus == "timeout" || timeoutStatus == "failed") << timeoutStatus;
}

// ========== inbox: report's third argument non-string + disconnect idempotency ==========

TEST(A11Batch11GlueTest, InboxReportNonStringResultBranch) {
    const auto mod = getModule("inbox");
    ASSERT_EQ(mod.name, "inbox");

    // args[2] neither string nor null -> resultStr takes the "{}" simplification
    // branch (545), and the handle is invalid -> missing client returns false
    EXPECT_EQ(call(mod, "report", {ScriptValue::fromInt(987654),
                                   ScriptValue::fromString("m"),
                                   ScriptValue::fromInt(5)}).asBool(), false);
}

// ========== Bitmap: manual BMP parsing tolerance and save failure branches ==========

TEST(A11Batch11GlueTest, BitmapBmpParsingAndSaveFailureBranches) {
    // Platform temp directory + process-unique subdirectory (/tmp does not exist on Windows, measured on Windows CI)
    const std::string dir = (fs::temp_directory_path() /
        ("batch11_bmp_" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()))).string();
    std::filesystem::create_directories(dir);

    // File smaller than both headers combined -> header read fails (310-311; valid under root too)
    {
        std::ofstream tiny(dir + "/tiny.bmp", std::ios::binary);
        tiny << "BM\x00\x00";
    }
    EXPECT_EQ(Bitmap::fromFile(dir + "/tiny.bmp"), nullptr);

    // Bad signature / bad planes / bad bitCount -> rejected by header validation (321).
    // Windows uses the GDI+ system decoder: it rejects a bad signature but is
    // lenient on the planes/bitCount header fields (still parses a 2x2 image,
    // measured on Windows CI) — assert per each platform's real semantics
    writeBytes(dir + "/badsig.bmp", makeBmpBytes(2, 2, 24, /*badSignature=*/true));
    EXPECT_EQ(Bitmap::fromFile(dir + "/badsig.bmp"), nullptr);
    writeBytes(dir + "/badplanes.bmp", makeBmpBytes(2, 2, 24, false, /*badPlanes=*/true));
    // The lenient tier = the platform system decoder (Windows GDI+) or cv::imread
    // (vision build): both are lenient on the planes/bitCount header fields
    // (still parse the 2x2 image) — assert per each platform's real semantics;
    // only the manual BMP parser (the no-vision POSIX profile) rejects strictly
#if defined(_WIN32) || defined(WINGMAN_ENABLE_VISION)
    EXPECT_NE(Bitmap::fromFile(dir + "/badplanes.bmp"), nullptr);
#else
    EXPECT_EQ(Bitmap::fromFile(dir + "/badplanes.bmp"), nullptr);
#endif
    writeBytes(dir + "/badbpp.bmp", makeBmpBytes(2, 2, 24, false, false, /*badBitCount=*/true));
#if defined(_WIN32) || defined(WINGMAN_ENABLE_VISION)
    EXPECT_NE(Bitmap::fromFile(dir + "/badbpp.bmp"), nullptr);
#else
    EXPECT_EQ(Bitmap::fromFile(dir + "/badbpp.bmp"), nullptr);
#endif

    // Truncated pixel data -> row read fails (341)
    writeBytes(dir + "/truncated.bmp", makeBmpBytes(2, 2, 24, false, false, false, /*truncatePixelsTo=*/1));
    EXPECT_EQ(Bitmap::fromFile(dir + "/truncated.bmp"), nullptr);

    // A complete 24bpp file parses successfully (regression guard: no-vision builds
    // take the manual parser, vision builds take cv::imread — both must be non-null)
    writeBytes(dir + "/ok.bmp", makeBmpBytes(2, 2, 24));
    EXPECT_NE(Bitmap::fromFile(dir + "/ok.bmp"), nullptr);

    // Exists but unreadable -> ifstream cannot open (303; root ignores file
    // permissions, so skip).
    // POSIX file-permission semantics; not applicable on Windows (MSVC has no
    // geteuid and the permission model differs)
#ifndef _WIN32
    if (geteuid() != 0) {
        writeBytes(dir + "/noread.bmp", makeBmpBytes(2, 2, 24));
        ::chmod((dir + "/noread.bmp").c_str(), 0000);
        EXPECT_EQ(Bitmap::fromFile(dir + "/noread.bmp"), nullptr);
        ::chmod((dir + "/noread.bmp").c_str(), 0644);
    }
#endif

    // save: invalid width/height (778) / unopenable path (807)
    Bitmap empty(0, 4);
    EXPECT_EQ(empty.save(dir + "/empty.bmp"), false);
    Bitmap valid(8, 8);
    EXPECT_EQ(valid.save((fs::temp_directory_path() /
        "batch11_no_such_dir" / "x.bmp").string()), false);

    // /dev/full: opens fine but the buffer flush hits ENOSPC -> row write fails (828).
    // Stream buffering means the header never hits disk before returning; only
    // large row data triggers the stream error
    Bitmap big(64, 64);
    EXPECT_EQ(big.save("/dev/full"), false);

    // Regular-path save succeeds (regression guard)
    EXPECT_EQ(valid.save(dir + "/saved.bmp"), true);

    std::filesystem::remove_all(dir);
}

// ========== Screen: static bounds query (runs with or without X) ==========

TEST(A11Batch11GlueTest, ScreenBoundsStaticQuery) {
    // The Linux implementation assembles via createPlatformScreen (969-970);
    // without X it takes the uninitialized {0,0,1920,1080} fallback, so the
    // assertions stay loose
    const Rect bounds = Screen::getScreenBounds();
    EXPECT_GE(bounds.width, 0);
    EXPECT_GE(bounds.height, 0);
}
