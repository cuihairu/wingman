// Gap-filling for the systemwatch script-module bridge: system_watcher_test
// already covers registration/unregister/gating basics; this file completes the
// remaining branches -- the argument-validation matrix, windowWatch gating and
// bookkeeping, clearAll, all watchCount branches, and real callback firing
// (payload construction / EventHub broadcast / script callback / two catches).
// Process-leg triggering is cross-platform (the controlled-child factory is
// the same as system_watcher_test: Linux = unique-name shebang script, Windows
// = copy ping.exe to a unique name and self-exit); the window leg uses
// TestX11Window to write _NET_CLIENT_LIST directly (the enumerate data source)
// under a WM-less Xvfb, compiling only on Linux and skipping when no X at
// runtime. Windows CI is the sole codecov data source, so the file compiles
// unconditionally, with platform differences folded into in-file branches
// (same precedent as system_watcher_test.cpp).
#include <gtest/gtest.h>
#include "wingman/script/module_registry.hpp"
#include "wingman/event.hpp"
#include "wingman/system_watcher.hpp"
#include "wingman/process.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

#ifdef __linux__
// Window-leg (Linux-only) facilities: TestX11Window / X11ServerLockGuard /
// openX11Display (entered this TU via the in-header using; Xlib headers come
// along)
#include "platform_x11_test_common.hpp"
#endif

using wingman::script::ModuleDescriptor;
using wingman::script::ScriptValue;
using wingman::EventHub;
using wingman::EventMessage;

namespace {

bool findModule(const char* name, ModuleDescriptor& out) {
    for (const auto& mod : wingman::script::modules::getAllModules()) {
        if (mod.name == name) {
            out = mod; // copy by value: taking the address of an element from getAllModules()' temporary vector dangles
            return true;
        }
    }
    return false;
}

const ModuleDescriptor::FunctionEntry* findFunction(
    const ModuleDescriptor& mod, const char* name) {
    for (const auto& fn : mod.functions) {
        if (fn.name == name) return &fn;
    }
    return nullptr;
}

ScriptValue nullCallable(const std::vector<ScriptValue>&) {
    return ScriptValue::null();
}

template <typename Pred>
bool waitFor(Pred pred, int maxMs = 6000) {
    for (int waited = 0; waited < maxMs; waited += 50) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return pred();
}

// Controlled child-process factory (same as system_watcher_test's
// UniqueSleepChild): unique-name children, mixing the process pid to avoid
// parallel collisions; self-exit on expiry, grace termination then fallback
// force kill on destruction.
class ModuleProbeChild {
public:
    explicit ModuleProbeChild(const std::string& tag) {
        static std::atomic<int> seq{0};
        const auto name = "wsw_" + tag + "_" +
                          std::to_string(wingman::Process::getCurrentId()) + "_" +
                          std::to_string(seq.fetch_add(1));
        binDir_ = std::filesystem::temp_directory_path() /
            ("wsw-bin-" + name);
        std::filesystem::create_directories(binDir_);
#ifdef _WIN32
        name_ = name + ".exe"; // process name = image filename including .exe (consistent across both sites)
        bin_ = binDir_ / name_;
        char sysDir[MAX_PATH] = {};
        if (GetSystemDirectoryA(sysDir, MAX_PATH) == 0) return;
        std::error_code copyEc;
        std::filesystem::copy_file(
            std::filesystem::path(sysDir) / "ping.exe", bin_,
            std::filesystem::copy_options::overwrite_existing, copyEc);
        if (copyEc) return;
        pid_ = wingman::Process::start(bin_.string(),
                                       "127.0.0.1 -n " + std::to_string(kSeconds + 1), "");
#else
        name_ = name;
        bin_ = binDir_ / name;
        {
            std::error_code ec;
            std::ofstream script(bin_, std::ios::binary | std::ios::trunc);
            if (!script) return;
            script << "#!/bin/sh\n"
                   << "sleep " << kSeconds << " &\n"
                   << "trap 'kill $! 2>/dev/null' TERM\n"
                   << "wait $!\n";
            script.close();
            std::filesystem::permissions(bin_, std::filesystem::perms::owner_exec,
                std::filesystem::perm_options::add, ec);
            if (ec) return;
        }
        pid_ = wingman::Process::start(bin_.string(), "", "");
#endif
    }
    ~ModuleProbeChild() {
        if (pid_ > 0 && wingman::Process::exists(pid_)) {
            wingman::Process::terminate(pid_, false);
            wingman::Process::wait(pid_, 3000);
            if (wingman::Process::exists(pid_)) {
                wingman::Process::terminate(pid_, true);
                wingman::Process::wait(pid_, 3000);
            }
        }
        std::error_code ec;
        std::filesystem::remove_all(binDir_, ec);
    }
    ModuleProbeChild(const ModuleProbeChild&) = delete;
    ModuleProbeChild& operator=(const ModuleProbeChild&) = delete;

    wingman::ProcessId pid() const { return pid_; }
    const std::string& name() const { return name_; }
    bool ok() const { return pid_ > 0 && !name_.empty(); }
private:
    static constexpr int kSeconds = 6;
    wingman::ProcessId pid_ = 0;
    std::string name_;
    std::filesystem::path binDir_;
    std::filesystem::path bin_;
};

struct ProcEvent {
    std::string action;
    int64_t pid = 0;
    std::string name;
};

} // namespace

TEST(SystemWatchModuleGapsTest, ProcessWatchArgumentValidation) {
    ModuleDescriptor mod;
    ASSERT_TRUE(findModule("systemwatch", mod));
    const auto* processWatch = findFunction(mod, "processWatch");
    ASSERT_NE(processWatch, nullptr);

    wingman::SystemWatcher::defaultInstance().unwatchAll(); // clear the slate
    // No args / last arg not callable -> 0
    EXPECT_EQ((*processWatch)({}).asInt(), 0);
    EXPECT_EQ((*processWatch)({ScriptValue::fromString("not-a-callable")}).asInt(), 0);
    EXPECT_EQ((*processWatch)({ScriptValue::fromInt(1)}).asInt(), 0);
    EXPECT_EQ(wingman::SystemWatcher::defaultInstance().count(), 0u);
}

TEST(SystemWatchModuleGapsTest, WindowWatchValidationAndBookkeeping) {
    ModuleDescriptor mod;
    ASSERT_TRUE(findModule("systemwatch", mod));
    const auto* windowWatch = findFunction(mod, "windowWatch");
    const auto* unwatch = findFunction(mod, "unwatch");
    ASSERT_NE(windowWatch, nullptr);
    ASSERT_NE(unwatch, nullptr);

    wingman::SystemWatcher::defaultInstance().unwatchAll(); // clear the slate

    // No args / last arg not callable -> 0
    EXPECT_EQ((*windowWatch)({}).asInt(), 0);
    EXPECT_EQ((*windowWatch)({ScriptValue::fromString("just-a-title")}).asInt(), 0);

    // Non-thread-safe callable is rejected + systemwatch.error event (the
    // processWatch gate already has an existing case; the windowWatch leg
    // covers the same gate independently)
    std::string errorText;
    const uint64_t sub = EventHub::instance().subscribe("systemwatch.error",
        [&](const EventMessage& msg) { errorText = msg.payload.value("error", ""); });
    ASSERT_NE(sub, 0u);
    ScriptValue badCallable = ScriptValue::fromCallable(
        [](const std::vector<ScriptValue>&) { return ScriptValue::null(); }, false);
    EXPECT_EQ((*windowWatch)({badCallable}).asInt(), 0);
    EXPECT_EQ((*windowWatch)({ScriptValue::fromString("t"), badCallable}).asInt(), 0);
    EXPECT_FALSE(errorText.empty());
    EventHub::instance().unsubscribe(sub);

    // Thread-safe callable: register with a title -> unregister true -> duplicate unregister false
    const int64_t id = (*windowWatch)({ScriptValue::fromString("no-such-window-xyz"),
                                       ScriptValue::fromCallable(nullCallable, true)}).asInt();
    ASSERT_GT(id, 0);
    EXPECT_EQ(wingman::SystemWatcher::defaultInstance().count(wingman::SystemWatchKind::Window), 1u);
    EXPECT_EQ((*unwatch)({ScriptValue::fromInt(id)}).asBool(), true);
    EXPECT_EQ((*unwatch)({ScriptValue::fromInt(id)}).asBool(), false);
}

TEST(SystemWatchModuleGapsTest, ClearAllAndWatchCountVariants) {
    ModuleDescriptor mod;
    ASSERT_TRUE(findModule("systemwatch", mod));
    const auto* processWatch = findFunction(mod, "processWatch");
    const auto* windowWatch = findFunction(mod, "windowWatch");
    const auto* clearAll = findFunction(mod, "clearAll");
    const auto* watchCount = findFunction(mod, "watchCount");
    ASSERT_NE(processWatch, nullptr);
    ASSERT_NE(windowWatch, nullptr);
    ASSERT_NE(clearAll, nullptr);
    ASSERT_NE(watchCount, nullptr);

    wingman::SystemWatcher::defaultInstance().unwatchAll(); // clear the slate: counts start from zero

    ScriptValue okCallable = ScriptValue::fromCallable(nullCallable, true);
    ASSERT_GT((*processWatch)({ScriptValue::fromString("p-xyz"), okCallable}).asInt(), 0);
    ASSERT_GT((*windowWatch)({ScriptValue::fromString("w-xyz"), okCallable}).asInt(), 0);

    // All watchCount branches: default = everything; process/window by kind; unknown kind = 0
    EXPECT_EQ((*watchCount)({}).asInt(), 2);
    EXPECT_EQ((*watchCount)({ScriptValue::fromString("process")}).asInt(), 1);
    EXPECT_EQ((*watchCount)({ScriptValue::fromString("window")}).asInt(), 1);
    EXPECT_EQ((*watchCount)({ScriptValue::fromString("bogus")}).asInt(), 0);

    // clearAll clears everything and returns null
    const ScriptValue cleared = (*clearAll)({});
    EXPECT_EQ((*watchCount)({}).asInt(), 0);
    EXPECT_TRUE(cleared.isNull() || cleared.asInt() == 0);
}

// Real callback-body firing (cross-platform): controlled child processes
// drive started/exited. Priming discipline: events only fire after primed is
// set (not on the first poll) -- after registering, spawn a canary child;
// observing its started proves the worker is alive and at least one poll has
// run (all entries primed), after which child2's started/exited are race-free.
// The canary/child2 started events are asserted by pid, not by name: if the
// first poll falls into the fork->exec window (lengthened under high load), the
// event carries a pre-exec transitional name -- name correctness belongs to
// watcher diff semantics (pinned by existing watcher cases), while this case
// only pins the module bridge. The recording callback verifies payload
// construction (object shape + get of three keys); the throwing callback
// naturally walks both catch paths across multiple event polls. Wait budgets
// are relaxed: on a loaded shared machine the worker thread and poll cadence
// can be delayed by seconds.
TEST(SystemWatchModuleGapsTest, ProcessCallbackPayloadEventAndErrorPaths) {
    ModuleDescriptor mod;
    ASSERT_TRUE(findModule("systemwatch", mod));
    const auto* processWatch = findFunction(mod, "processWatch");
    const auto* unwatch = findFunction(mod, "unwatch");
    ASSERT_NE(processWatch, nullptr);
    ASSERT_NE(unwatch, nullptr);

    wingman::SystemWatcher::defaultInstance().unwatchAll(); // clear the slate

    std::mutex mutex;
    std::vector<ProcEvent> callbackEvents; // script callback payload (object shape)
    const ScriptValue recordingCallable = ScriptValue::fromCallable(
        [&](const std::vector<ScriptValue>& args) {
            if (args.empty() || !args[0].isObject()) return ScriptValue::null();
            ProcEvent e;
            if (const auto* a = args[0].get("action")) e.action = a->asString();
            if (const auto* p = args[0].get("pid")) e.pid = p->asInt();
            if (const auto* n = args[0].get("name")) e.name = n->asString();
            std::lock_guard<std::mutex> lock(mutex);
            callbackEvents.push_back(e);
            return ScriptValue::null();
        }, true);

    // Throwing callback: first firing throws std::exception, later ones throw a non-std object
    std::atomic<int> throwPhase{0};
    const ScriptValue throwingCallable = ScriptValue::fromCallable(
        [&](const std::vector<ScriptValue>&) {
            if (throwPhase.fetch_add(1) == 0) {
                throw std::runtime_error("systemwatch probe");
            }
            throw 42;
            return ScriptValue::null(); // unreachable: return type must align with CallableFunc
        }, true);

    // EventHub broadcast surface (the path bridged by native-layer subscriptions)
    std::atomic<int> hubStarted{0};
    const uint64_t sub = EventHub::instance().subscribe("systemwatch.process",
        [&](const EventMessage& msg) {
            if (msg.payload.value("action", "") == "started") {
                ++hubStarted;
            }
        });
    ASSERT_NE(sub, 0u);

    // The empty-name, callable-only argument shape also covers the callable-only name-extraction branch
    const int64_t idRec = (*processWatch)({recordingCallable}).asInt();
    const int64_t idThrow = (*processWatch)({throwingCallable}).asInt();
    ASSERT_GT(idRec, 0);
    ASSERT_GT(idThrow, 0);

    const auto hasEvent = [&](const char* action, wingman::ProcessId pid) {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& e : callbackEvents) {
            if (e.action == action && e.pid == static_cast<int64_t>(pid)) return true;
        }
        return false;
    };

    // Priming proof: periodically spawn probes until any started is observed.
    // The first poll silently absorbs processes that predate it (under starvation
    // the first poll may arrive seconds late), while probes spawned after the
    // first poll are certain to emit started -- spawning probes in rounds
    // decouples them from the first poll's arrival. Observing it proves the
    // worker is alive and all entries are primed.
    std::vector<std::unique_ptr<ModuleProbeChild>> probes;
    bool primed = false;
    for (int attempt = 0; attempt < 10 && !primed; ++attempt) {
        probes.push_back(std::make_unique<ModuleProbeChild>("q"));
        ASSERT_TRUE(probes.back()->ok());
        primed = waitFor([&] {
            for (const auto& p : probes) {
                if (hasEvent("started", p->pid())) return true;
            }
            return false;
        }, 2000);
    }
    ASSERT_TRUE(primed)
        << "no probe started observed — worker never ran a post-primed poll";

    // child2 is spawned after the priming proof -> started is certain (the name may be transitional, so assert by pid)
    ModuleProbeChild child2("r");
    ASSERT_TRUE(child2.ok());
    for (int i = 0; i < 30; ++i) {
        if (wingman::Process::getName(child2.pid()) == child2.name()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT_TRUE(waitFor([&] { return hasEvent("started", child2.pid()); }, 10000))
        << "started payload not delivered to script callback";
    EXPECT_TRUE(waitFor([&] { return hubStarted.load() > 0; }, 10000))
        << "systemwatch.process event not broadcast";

    // child2 is in the baseline; grace-terminate -> exited; the throwing callback walks both catch paths across the event stream
    wingman::Process::terminate(child2.pid(), false);
    ASSERT_TRUE(wingman::Process::wait(child2.pid(), 5000));
    EXPECT_TRUE(waitFor([&] { return hasEvent("exited", child2.pid()); }, 10000))
        << "exited payload not delivered to script callback";
    EXPECT_TRUE(waitFor([&] { return throwPhase.load() >= 1; }))
        << "std::exception catch path not exercised";
    EXPECT_TRUE(waitFor([&] { return throwPhase.load() >= 2; }))
        << "catch(...) path not exercised";

    EXPECT_EQ((*unwatch)({ScriptValue::fromInt(idRec)}).asBool(), true);
    EXPECT_EQ((*unwatch)({ScriptValue::fromInt(idThrow)}).asBool(), true);
    EventHub::instance().unsubscribe(sub);
    wingman::SystemWatcher::defaultInstance().unwatchAll();
}

#ifdef __linux__

// Real callback-body firing on the window leg: TestX11Window writes
// _NET_CLIENT_LIST directly (the enumerate data source) -> opened; flips
// _NET_WM_NAME -> changed; destroys -> closed; a second window walks another
// opened/closed round. The throwing window callback naturally walks both catch
// paths across the event polls. Priming discipline: under heavy load on a
// shared machine the worker thread may not be scheduled for seconds (the first
// poll is starved); if window stimulation precedes the first poll it is
// absorbed by the baseline and opened never fires -- so register first, then
// spawn a process canary; observing process started proves the worker is alive
// and that the same pollOnce cycle set primed for all entries, with all window
// stimulation queued after it, making the full chain race-free. The skip probe
// comes before registration (GTEST_SKIP returns directly; registering first
// would leak entries into later cases on a no-X environment).
TEST(SystemWatchModuleGapsTest, WindowCallbackOpenedChangedClosedPaths) {
    ModuleDescriptor mod;
    ASSERT_TRUE(findModule("systemwatch", mod));
    const auto* windowWatch = findFunction(mod, "windowWatch");
    const auto* unwatch = findFunction(mod, "unwatch");
    ASSERT_NE(windowWatch, nullptr);
    ASSERT_NE(unwatch, nullptr);

    X11ServerLockGuard x11Lock; // root properties are global X-server state, serialized across processes
    Display* d = openX11Display(nullptr);
    if (!d) {
        GTEST_SKIP() << "X display unavailable — window firing needs a live X server";
    }

    wingman::SystemWatcher::defaultInstance().unwatchAll(); // clear the slate

    const std::string token = "wswprobe-" + std::to_string(wingman::Process::getCurrentId());

    std::mutex mutex;
    int openedCount = 0;
    int changedCount = 0;
    int closedCount = 0;
    const ScriptValue recordingCallable = ScriptValue::fromCallable(
        [&](const std::vector<ScriptValue>& args) {
            if (args.empty() || !args[0].isObject()) return ScriptValue::null();
            if (const auto* a = args[0].get("action")) {
                std::lock_guard<std::mutex> lock(mutex);
                const std::string action = a->asString();
                if (action == "opened") ++openedCount;
                else if (action == "changed") ++changedCount;
                else if (action == "closed") ++closedCount;
            }
            return ScriptValue::null();
        }, true);

    std::atomic<int> throwPhase{0};
    const ScriptValue throwingCallable = ScriptValue::fromCallable(
        [&](const std::vector<ScriptValue>&) {
            if (throwPhase.fetch_add(1) == 0) {
                throw std::runtime_error("window probe");
            }
            throw 42;
            return ScriptValue::null(); // unreachable: return type must align with CallableFunc
        }, true);

    // Process canary: spawn a child after registering -> started is certain (assert by pid; the name may be transitional)
    const auto* processWatch = findFunction(mod, "processWatch");
    ASSERT_NE(processWatch, nullptr);
    std::atomic<int> canaryStarted{0};
    const ScriptValue canaryCallable = ScriptValue::fromCallable(
        [&](const std::vector<ScriptValue>& args) {
            if (args.empty() || !args[0].isObject()) return ScriptValue::null();
            if (const auto* a = args[0].get("action")) {
                if (a->asString() == "started") ++canaryStarted;
            }
            return ScriptValue::null();
        }, true);

    // The recording callback uses the unique-name token (substring-match path); the throwing callback uses an empty name (all-window diff)
    const int64_t idRec = (*windowWatch)({ScriptValue::fromString(token), recordingCallable}).asInt();
    const int64_t idThrow = (*windowWatch)({throwingCallable}).asInt();
    const int64_t idCanary = (*processWatch)({canaryCallable}).asInt();
    ASSERT_GT(idRec, 0);
    ASSERT_GT(idThrow, 0);
    ASSERT_GT(idCanary, 0);

    ModuleProbeChild canary("w");
    ASSERT_TRUE(canary.ok());
    for (int i = 0; i < 30; ++i) {
        if (wingman::Process::getName(canary.pid()) == canary.name()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    // Relaxed budget: under high load, the worker thread may not be scheduled for seconds
    ASSERT_TRUE(waitFor([&] { return canaryStarted.load() > 0; }, 15000))
        << "process canary never fired — worker thread not scheduled";

    // -- worker is proven alive and primed; window stimulation is now race-free --
    const auto countGE = [&](const int* counter, int want) {
        std::lock_guard<std::mutex> lock(mutex);
        return *counter >= want;
    };

    // Create a window whose title contains the token -> opened (payload
    // construction + EventHub broadcast + callback); flip the title (write the
    // property on this connection + XSync so the server state is immediately
    // visible to the facade connection) -> changed; a second window walks an
    // opened/closed round. By now the throwing callback has fired at least
    // twice, so both catch paths have been traversed.
    const std::string title = "Wingman SW Probe " + token;
    {
        TestX11Window win(10, 10, 120, 80, title.c_str());
        ASSERT_TRUE(win.valid());
        EXPECT_TRUE(waitFor([&] { return countGE(&openedCount, 1); }, 10000))
            << "opened not delivered to script callback";

        const std::string newTitle = "Wingman SW Renamed " + token;
        XChangeProperty(d, static_cast<Window>(win.handle()),
                        XInternAtom(d, "_NET_WM_NAME", False),
                        XInternAtom(d, "UTF8_STRING", False), 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(newTitle.c_str()),
                        static_cast<int>(newTitle.size()));
        XSync(d, False);
        EXPECT_TRUE(waitFor([&] { return countGE(&changedCount, 1); }, 10000))
            << "changed not delivered to script callback";

        const std::string title2 = "Wingman SW Second " + token;
        {
            TestX11Window win2(10, 100, 120, 80, title2.c_str());
            ASSERT_TRUE(win2.valid());
            EXPECT_TRUE(waitFor([&] { return countGE(&openedCount, 2); }, 10000))
                << "second opened not delivered";
        } // win2 destruction -> closed
        EXPECT_TRUE(waitFor([&] { return countGE(&closedCount, 1); }, 10000))
            << "closed (win2) not delivered";
    } // win destruction (root property cleanup) -> closed
    EXPECT_TRUE(waitFor([&] { return countGE(&closedCount, 2); }, 10000))
        << "closed (win) not delivered";
    EXPECT_TRUE(waitFor([&] { return throwPhase.load() >= 2; }))
        << "catch paths not exercised";

    XCloseDisplay(d);

    EXPECT_EQ((*unwatch)({ScriptValue::fromInt(idRec)}).asBool(), true);
    EXPECT_EQ((*unwatch)({ScriptValue::fromInt(idThrow)}).asBool(), true);
    EXPECT_EQ((*unwatch)({ScriptValue::fromInt(idCanary)}).asBool(), true);
    wingman::SystemWatcher::defaultInstance().unwatchAll();
}

#endif // __linux__
