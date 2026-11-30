// SystemWatcher unified system-event-source test (development-todo "unified
// process/window/file change event source", process/window legs): real child
// processes drive the started/exited diff (controlled self-exiting children,
// same approach as posix_process_coverage_test); the window leg only asserts the
// primed baseline and no-crash with no X / with X / no desktop session (the
// window set drifts with the environment, so no event-count assertions).
// The script-module surface (gating/query/unregister) is called directly via
// ModuleDescriptor functions (same pattern as script_modules_test). watch()
// auto-starts a worker thread polling (500ms), concurrent with the test main
// thread's manual pollOnce -- assertions always poll forward for "appeared",
// never assuming exactly once. Cross-platform compilation since 2026-11-08:
// the controlled child is now a platform-branched factory (Linux = unique-name
// shebang script; Windows = copy ping.exe to a unique name and self-exit via
// -n), with no platform divergence in the file itself; the original POSIX-only
// gate made Windows CI coverage miss all of SystemWatcher's substance.
#include <gtest/gtest.h>
#include "wingman/system_watcher.hpp"
#include "wingman/process.hpp"
#include "wingman/event.hpp"
#include "wingman/script/module_registry.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

using namespace wingman;
using wingman::script::ModuleDescriptor;
using wingman::script::ScriptValue;

namespace {

// Controlled child-process factory: generates uniquely-named children (mixing
// the process pid + a counter) -- each target process name is exclusive to a
// case, so under ctest -j parallel same-family cases' children do not trigger
// each other's diff events (sharing "sleep"/"ping" names would step on each
// other). Linux: /bin/sleep is a coreutils multiplexer symlink, and after
// copying file contents argv[0] dispatch by basename would exit immediately with
// "unknown program", so execvp runs the shebang script directly (comm = script
// name = target name). The unique name is limited by the 15-char comm
// truncation: prefix 4 + tag 1 + pid <= 7 + separator 1 + seq 1 = 14. Windows:
// copy system ping.exe to a unique name (process name = image filename including
// .exe); `-n <kSeconds+1>` self-exits about once per second, equivalent to a
// controlled sleep. The child self-exits on expiry; destruction first sends a
// TERM grace period then falls back to a force kill, so nothing leaks.
class UniqueSleepChild {
public:
    explicit UniqueSleepChild(const std::string& tag) {
        static std::atomic<int> seq{0};
        const auto name = "wmw_" + tag + "_" +
                          std::to_string(Process::getCurrentId()) + "_" +
                          std::to_string(seq.fetch_add(1));
        binDir_ = std::filesystem::temp_directory_path() /
            ("wmw-bin-" + name);
        std::filesystem::create_directories(binDir_);
#ifdef _WIN32
        // The name includes .exe (GetModuleFileNameExA basename semantics; matching across both sites is enough)
        name_ = name + ".exe";
        bin_ = binDir_ / name_;
        char sysDir[MAX_PATH] = {};
        if (GetSystemDirectoryA(sysDir, MAX_PATH) == 0) return;
        std::error_code copyEc;
        std::filesystem::copy_file(
            std::filesystem::path(sysDir) / "ping.exe", bin_,
            std::filesystem::copy_options::overwrite_existing, copyEc);
        if (copyEc) return;
        pid_ = Process::start(bin_.string(),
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
        pid_ = Process::start(bin_.string(), "");
#endif
    }
    ~UniqueSleepChild() {
        if (pid_ > 0 && Process::exists(pid_)) {
            Process::terminate(pid_, false); // grace termination
            Process::wait(pid_, 3000);
            if (Process::exists(pid_)) { // fallback force kill
                Process::terminate(pid_, true);
                Process::wait(pid_, 3000);
            }
        }
        std::error_code ec;
        std::filesystem::remove_all(binDir_, ec);
    }
    UniqueSleepChild(const UniqueSleepChild&) = delete;
    UniqueSleepChild& operator=(const UniqueSleepChild&) = delete;

    ProcessId pid() const { return pid_; }
    // Target process name (unique name; includes .exe on Windows); empty if start failed
    const std::string& name() const { return name_; }
    bool ok() const { return pid_ > 0 && !name_.empty(); }
private:
    static constexpr int kSeconds = 4; // self-exit duration for the child: covers the baseline-establishment window
    ProcessId pid_ = 0;
    std::string name_;
    std::filesystem::path binDir_;
    std::filesystem::path bin_;
};

struct ProcEvent {
    std::string action;
    int64_t pid = 0;
    std::string name;
};

// Drive with manual pollOnce until the predicate holds (fork returning does
// not mean exec'd yet: there is a window where enumerate's comm changes from
// core_tests to sleep; the poll-forward discipline matches the posix_process tests)
template <typename Pred>
bool pollUntil(SystemWatcher& watcher, Pred pred, int maxMs = 3000) {
    for (int waited = 0; waited < maxMs; waited += 20) {
        watcher.pollOnce();
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    watcher.pollOnce();
    return pred();
}

// Copy the module by value into a stable object (getAllModules() returns a
// temporary vector -- taking the address of an element there would dangle; the
// data only looks valid by luck when the Linux heap is not reused; see the
// existing module-glue getModule-by-value discipline)
bool findModule(const char* name, ModuleDescriptor& out) {
    for (const auto& mod : wingman::script::modules::getAllModules()) {
        if (mod.name == name) {
            out = mod;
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

} // namespace

TEST(SystemWatcherTest, ProcessStartedAndExitedEvents) {
    UniqueSleepChild child("a");
    ASSERT_TRUE(child.ok());
    // Wait for the process name to settle to the unique name (Linux fork
    // returning does not mean exec'd yet; on Windows getName may be briefly
    // empty during module-table init -- both sides need a stable name before
    // establishing the baseline)
    for (int i = 0; i < 30; ++i) {
        if (Process::getName(child.pid()) == child.name()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    SystemWatcher watcher;
    std::mutex mutex;
    std::vector<ProcEvent> events;
    const uint64_t id = watcher.watchProcess(child.name(), [&](const std::string& action,
                                                          int64_t pid, const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex);
        events.push_back({action, pid, name});
    });
    ASSERT_NE(id, 0u);

    // The first poll only establishes the baseline: the target is already running but absorbed by it, so no events may fire
    watcher.pollOnce();
    {
        std::lock_guard<std::mutex> lock(mutex);
        EXPECT_TRUE(events.empty());
    }

    // Target process exits -> exited event
    ASSERT_TRUE(Process::wait(child.pid(), 8000));

    ASSERT_TRUE(pollUntil(watcher, [&] {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& e : events) {
            if (e.action == "exited" && e.pid == static_cast<int64_t>(child.pid())) return true;
        }
        return false;
    })) << "exited event for pid " << child.pid() << " not observed";
}

TEST(SystemWatcherTest, PrimedBaselineSuppressesExistingProcesses) {
    UniqueSleepChild child("b");
    ASSERT_TRUE(child.ok());
    // Wait for the process name to settle to the unique name (same startup-window discipline on both platforms)
    for (int i = 0; i < 30; ++i) {
        if (Process::getName(child.pid()) == child.name()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    SystemWatcher watcher;
    std::mutex mutex;
    std::vector<ProcEvent> events;
    watcher.watchProcess(child.name(), [&](const std::string& action,
                                      int64_t pid, const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex);
        events.push_back({action, pid, name});
    });
    // First poll: the sleep process is already running -> baseline established, no started event
    watcher.pollOnce();
    {
        std::lock_guard<std::mutex> lock(mutex);
        EXPECT_TRUE(events.empty());
    }
    // Second poll: the target is still running -> still no events
    watcher.pollOnce();
    {
        std::lock_guard<std::mutex> lock(mutex);
        EXPECT_TRUE(events.empty());
    }
}

TEST(SystemWatcherTest, UnwatchStopsEvents) {
    SystemWatcher watcher;
    std::mutex mutex;
    int startedCount = 0;
    // The target name is exclusive to this case: children of parallel same-family cases do not trigger this observation
    const std::string target = "wmwatch_none_" + std::to_string(Process::getCurrentId());
    const uint64_t id = watcher.watchProcess(target, [&](const std::string& action,
                                                          int64_t pid, const std::string& name) {
        if (action == "started") {
            std::lock_guard<std::mutex> lock(mutex);
            ++startedCount;
        }
    });
    ASSERT_NE(id, 0u);
    watcher.pollOnce();

    EXPECT_TRUE(watcher.unwatch(id));
    EXPECT_FALSE(watcher.unwatch(id)); // second unregister returns false
    EXPECT_EQ(watcher.count(), 0u);

    UniqueSleepChild child("c");
    ASSERT_TRUE(child.ok());
    // Multiple polls after unregister: no subscription entry, no events
    for (int i = 0; i < 10; ++i) {
        watcher.pollOnce();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_EQ(startedCount, 0);
}

TEST(SystemWatcherTest, WatchCountByKind) {
    SystemWatcher watcher;
    EXPECT_EQ(watcher.count(), 0u);
    const uint64_t p = watcher.watchProcess("no-such-proc-xyz", [](const std::string&,
                                                                    int64_t, const std::string&) {});
    const uint64_t w = watcher.watchWindow("no-such-window-xyz", [](const std::string&,
                                                                    uint64_t, const std::string&) {});
    EXPECT_NE(p, 0u);
    EXPECT_NE(w, 0u);
    EXPECT_EQ(watcher.count(), 2u);
    EXPECT_EQ(watcher.count(SystemWatchKind::Process), 1u);
    EXPECT_EQ(watcher.count(SystemWatchKind::Window), 1u);
    watcher.unwatchAll();
    EXPECT_EQ(watcher.count(), 0u);
}

TEST(SystemWatcherTest, WindowWatchPrimedBaselineNoEvents) {
    SystemWatcher watcher;
    std::mutex mutex;
    std::vector<std::string> actions;
    const uint64_t id = watcher.watchWindow("", [&](const std::string& action,
                                                    uint64_t handle, const std::string& title) {
        std::lock_guard<std::mutex> lock(mutex);
        actions.push_back(action);
    });
    ASSERT_NE(id, 0u);
    // First poll primed: regardless of window enumeration results (empty list
    // with no X / windows present under xvfb), baseline establishment fires no events
    watcher.pollOnce();
    {
        std::lock_guard<std::mutex> lock(mutex);
        EXPECT_TRUE(actions.empty());
    }
    // Second poll: no events in a stable window environment; in parallel runs
    // window-set drift may produce events -- only assert no crash (registration
    // semantics are pinned by the count/unregister cases)
    watcher.pollOnce();
}

// ========== script-module surface (ModuleDescriptor direct calls) ==========

TEST(SystemWatchModuleTest, RegisteredInRegistry) {
    ModuleDescriptor mod;
    ASSERT_TRUE(findModule("systemwatch", mod));
    EXPECT_NE(findFunction(mod, "processWatch"), nullptr);
    EXPECT_NE(findFunction(mod, "windowWatch"), nullptr);
    EXPECT_NE(findFunction(mod, "unwatch"), nullptr);
    EXPECT_NE(findFunction(mod, "clearAll"), nullptr);
    EXPECT_NE(findFunction(mod, "watchCount"), nullptr);
}

TEST(SystemWatchModuleTest, NonThreadSafeCallableRejected) {
    ModuleDescriptor mod;
    ASSERT_TRUE(findModule("systemwatch", mod));
    const auto* processWatch = findFunction(mod, "processWatch");
    ASSERT_NE(processWatch, nullptr);

    // Clear leftovers from the default instance, then subscribe to the error event to verify the gate rejects
    SystemWatcher::defaultInstance().unwatchAll();
    std::string errorText;
    const uint64_t sub = EventHub::instance().subscribe("systemwatch.error",
        [&](const EventMessage& msg) {
            errorText = msg.payload.value("error", "");
        });
    ASSERT_NE(sub, 0u);

    ScriptValue badCallable = ScriptValue::fromCallable(
        [](const std::vector<ScriptValue>&) { return ScriptValue::null(); }, false);
    const ScriptValue result = (*processWatch)({badCallable});
    EXPECT_EQ(result.asInt(), 0); // 0 = registration failed
    EXPECT_FALSE(errorText.empty()); // the gate error event carries a message

    EventHub::instance().unsubscribe(sub);
    SystemWatcher::defaultInstance().unwatchAll();
}

TEST(SystemWatchModuleTest, ThreadSafeCallableRegistersAndUnwatches) {
    ModuleDescriptor mod;
    ASSERT_TRUE(findModule("systemwatch", mod));
    const auto* processWatch = findFunction(mod, "processWatch");
    const auto* unwatch = findFunction(mod, "unwatch");
    const auto* watchCount = findFunction(mod, "watchCount");
    ASSERT_NE(processWatch, nullptr);
    ASSERT_NE(unwatch, nullptr);
    ASSERT_NE(watchCount, nullptr);

    SystemWatcher::defaultInstance().unwatchAll();
    ScriptValue okCallable = ScriptValue::fromCallable(
        [](const std::vector<ScriptValue>&) { return ScriptValue::null(); }, true);
    const ScriptValue reg = (*processWatch)({ScriptValue::fromString("no-such-proc-xyz"), okCallable});
    ASSERT_GT(reg.asInt(), 0);
    EXPECT_EQ((*watchCount)({ScriptValue::fromString("process")}).asInt(), 1);

    EXPECT_EQ((*unwatch)({reg}).asBool(), true);
    EXPECT_EQ((*watchCount)({ScriptValue::fromString("process")}).asInt(), 0);
}

TEST(SystemWatchModuleTest, UnwatchInvalidIdFails) {
    ModuleDescriptor mod;
    ASSERT_TRUE(findModule("systemwatch", mod));
    const auto* unwatch = findFunction(mod, "unwatch");
    ASSERT_NE(unwatch, nullptr);
    EXPECT_EQ((*unwatch)({ScriptValue::fromInt(99999999)}).asBool(), false);
    // Non-integer arguments are rejected
    EXPECT_EQ((*unwatch)({ScriptValue::fromString("x")}).asBool(), false);
}
