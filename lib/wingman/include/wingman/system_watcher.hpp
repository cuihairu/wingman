#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace wingman {

// Watch categories: process snapshot diff / window snapshot diff (the file leg is
// handled by FileWatcher).
enum class SystemWatchKind { Process, Window };

// Unified system event source (polling v1): a background thread snapshots
// Process::enumerate() and Window::enumerate() at a fixed interval, diffs
// against the previous tick, and fires callbacks when a registered watch target
// is hit.
// This supplies the process and window legs of the "unified source for
// process/window/file changes" (file changes come from FileWatcher's native
// callbacks and the filewatcher script module; not duplicated here).
// Uses the existing cross-platform Process/Window abstractions, with no
// platform macros (thin-layer discipline).
// Lifetime: the first registration starts polling automatically; when all
// registrations are removed the thread self-checks and exits (the next
// registration restarts it); stop()/destruction stops explicitly and joins.
// Callbacks fire outside the lock and may lag an unwatch by one tick (ID is
// rechecked before firing; removed IDs do not fire).
// Known v1 limitation: processes/windows that appear and disappear within one
// poll interval may be missed (same as hotkey).
class SystemWatcher {
public:
    // Process event: pid is the process ID, name is the process name.
    // action ∈ started|exited.
    using ProcessCallback =
        std::function<void(const std::string& action, int64_t pid, const std::string& name)>;
    // Window event: handle is the window handle, title is the window title.
    // action ∈ opened|closed|changed (changed = title of the same handle
    // changed).
    using WindowCallback =
        std::function<void(const std::string& action, uint64_t handle, const std::string& title)>;

    // Process-wide default instance (used by the script systemwatch module;
    // a function-local static avoids static initialization order issues).
    // Tests should construct their own instance.
    static SystemWatcher& defaultInstance();

    SystemWatcher() = default;
    ~SystemWatcher();

    SystemWatcher(const SystemWatcher&) = delete;
    SystemWatcher& operator=(const SystemWatcher&) = delete;

    // Register a process watch. Empty name = watch all processes; non-empty =
    // exact match on the process name (consistent with Process::find). Returns
    // a registration ID (0 = failure: empty callback or the cap is reached).
    uint64_t watchProcess(const std::string& name, ProcessCallback callback);
    // Register a window watch. Empty title = all windows; non-empty = substring
    // match on the title (consistent with Window::find).
    uint64_t watchWindow(const std::string& title, WindowCallback callback);

    // Unregister (either category); returns false if the ID does not exist.
    bool unwatch(uint64_t id);
    // Remove all registrations (idempotent).
    void unwatchAll();

    size_t count() const;
    size_t count(SystemWatchKind kind) const;

    // Manual polling control (the script module can rely on automatic
    // start/stop via register/unregister)
    void start(uint32_t pollIntervalMs = 500);
    void stop();
    bool isRunning() const;

    // Single-tick scan (drives tests deterministically; production calls it
    // periodically from workerLoop). Diffs each registration and fires
    // callbacks. Public so tests do not depend on real timing.
    void pollOnce();

private:
    struct Entry {
        SystemWatchKind kind;
        std::string target; // empty = all
        ProcessCallback onProcess;
        WindowCallback onWindow;
        // Snapshot from the previous tick: process pid→name, window
        // handle→title.
        std::unordered_map<int64_t, std::string> lastProcesses;
        std::unordered_map<uint64_t, std::string> lastWindows;
        bool primed = false; // first tick builds the baseline: record the snapshot only, do not fire
    };

    void ensureRunning();
    void workerLoop();

    mutable std::mutex mutex_;
    std::unordered_map<uint64_t, Entry> entries_;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<uint32_t> intervalMs_{500};
    uint64_t nextId_ = 1;

    // Cap on triggered hits (guards against a pathological diff flooding in
    // one burst, same rationale as the event system's resource cap).
    static constexpr size_t kMaxEntries = 1000;
};

} // namespace wingman
