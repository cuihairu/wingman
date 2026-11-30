#include "wingman/system_watcher.hpp"

#include "wingman/process.hpp"
#include "wingman/window.hpp"

#include <chrono>
#include <utility>

namespace wingman {

SystemWatcher& SystemWatcher::defaultInstance() {
    static SystemWatcher instance;
    return instance;
}

SystemWatcher::~SystemWatcher() {
    stop();
}

uint64_t SystemWatcher::watchProcess(const std::string& name, ProcessCallback callback) {
    if (!callback) return 0;
    uint64_t id;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (entries_.size() >= kMaxEntries) return 0;
        id = nextId_++;
        Entry entry;
        entry.kind = SystemWatchKind::Process;
        entry.target = name;
        entry.onProcess = std::move(callback);
        entries_.emplace(id, std::move(entry));
    }
    // ensureRunning takes the lock itself; the caller must not hold it (non-recursive lock would self-deadlock)
    ensureRunning();
    return id;
}

uint64_t SystemWatcher::watchWindow(const std::string& title, WindowCallback callback) {
    if (!callback) return 0;
    uint64_t id;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (entries_.size() >= kMaxEntries) return 0;
        id = nextId_++;
        Entry entry;
        entry.kind = SystemWatchKind::Window;
        entry.target = title;
        entry.onWindow = std::move(callback);
        entries_.emplace(id, std::move(entry));
    }
    ensureRunning();
    return id;
}

bool SystemWatcher::unwatch(uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.erase(id) > 0;
}

void SystemWatcher::unwatchAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
}

size_t SystemWatcher::count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
}

size_t SystemWatcher::count(SystemWatchKind kind) const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t n = 0;
    for (const auto& [id, entry] : entries_) {
        if (entry.kind == kind) ++n;
    }
    return n;
}

void SystemWatcher::start(uint32_t pollIntervalMs) {
    if (pollIntervalMs > 0) {
        intervalMs_.store(pollIntervalMs);
    }
    ensureRunning();
}

void SystemWatcher::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.clear();
        running_ = false;
    }
    if (thread_.joinable()) {
        thread_.join();
    }
}

bool SystemWatcher::isRunning() const {
    return running_.load();
}

// ensureRunning starts the polling thread if none is running. The start check
// is under the lock, thread creation outside it: a self-exiting worker no
// longer touches mutex_, so the out-of-lock join returns immediately; if the
// previous thread was joined by stop(), joinable() is false and we skip it.
void SystemWatcher::ensureRunning() {
    bool needSpawn = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) {
            running_ = true;
            needSpawn = true;
        }
    }
    if (!needSpawn) return;
    if (thread_.joinable()) {
        thread_.join();
    }
    try {
        thread_ = std::thread([this] { workerLoop(); });
    } catch (const std::system_error&) {
        // Thread resources exhausted: invalidate registration so running_ matches the actual thread state
        std::lock_guard<std::mutex> lock(mutex_);
        running_ = false;
    }
}

// workerLoop polls periodically: when registrations are cleared it exits on
// its own and syncs running_ (the next registration restarts it). No lock is
// held on exit, so ensureRunning/stop can join outside the lock without deadlock.
void SystemWatcher::workerLoop() {
    while (true) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!running_ || entries_.empty()) {
                running_ = false;
                break;
            }
        }
        pollOnce();
        std::this_thread::sleep_for(std::chrono::milliseconds(intervalMs_.load()));
    }
}

void SystemWatcher::pollOnce() {
    // In one tick: first take full snapshots (one each for Process/Window),
    // then diff entries under the lock and collect hits, finally dispatch
    // outside the lock — the snapshot/dispatch ordering discipline matches
    // hotkey: callbacks may re-enter watch/unwatch, so entries are rechecked
    // by ID just before dispatch.
    std::vector<ProcessInfo> processes;
    std::vector<WindowInfo> windows;
    bool haveProcessSnapshot = false;
    bool haveWindowSnapshot = false;

    struct Hit {
        uint64_t id;
        bool isProcess;
        std::string action;
        int64_t pid = 0;
        uint64_t handle = 0;
        std::string name; // process name or window title
    };
    std::vector<Hit> hits;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (entries_.empty()) return;

        for (auto& [id, entry] : entries_) {
            if (entry.kind == SystemWatchKind::Process) {
                if (!haveProcessSnapshot) {
                    processes = Process::enumerate();
                    haveProcessSnapshot = true;
                }
                // Target process set: filter by registered name (empty = all;
                // exact match, same as Process::find).
                std::unordered_map<int64_t, std::string> current;
                for (const auto& info : processes) {
                    if (entry.target.empty() || info.name == entry.target) {
                        current.emplace(static_cast<int64_t>(info.pid), info.name);
                    }
                }
                if (entry.primed) {
                    for (const auto& [pid, name] : current) {
                        if (entry.lastProcesses.find(pid) == entry.lastProcesses.end()) {
                            hits.push_back({id, true, "started", pid, 0, name});
                        }
                    }
                    for (const auto& [pid, name] : entry.lastProcesses) {
                        if (current.find(pid) == current.end()) {
                            hits.push_back({id, true, "exited", pid, 0, name});
                        }
                    }
                }
                entry.lastProcesses = std::move(current);
            } else {
                if (!haveWindowSnapshot) {
                    windows = Window::enumerate();
                    haveWindowSnapshot = true;
                }
                std::unordered_map<uint64_t, std::string> current;
                for (const auto& info : windows) {
                    const uint64_t handle = Window::key(info.handle);
                    if (entry.target.empty() ||
                        info.title.find(entry.target) != std::string::npos) {
                        current.emplace(handle, info.title);
                    }
                }
                if (entry.primed) {
                    for (const auto& [handle, title] : current) {
                        auto prev = entry.lastWindows.find(handle);
                        if (prev == entry.lastWindows.end()) {
                            hits.push_back({id, false, "opened", 0, handle, title});
                        } else if (prev->second != title) {
                            hits.push_back({id, false, "changed", 0, handle, title});
                        }
                    }
                    for (const auto& [handle, title] : entry.lastWindows) {
                        if (current.find(handle) == current.end()) {
                            hits.push_back({id, false, "closed", 0, handle, title});
                        }
                    }
                }
                entry.lastWindows = std::move(current);
            }
            // The first tick only establishes a baseline, no dispatch (primed is set for both kinds).
            entry.primed = true;
        }
    }

    // Dispatch outside the lock, rechecking by ID first (entries may be
    // unwatched between snapshot and dispatch).
    for (const auto& hit : hits) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = entries_.find(hit.id);
        if (it == entries_.end()) continue;
        if (hit.isProcess && it->second.onProcess) {
            it->second.onProcess(hit.action, hit.pid, hit.name);
        } else if (!hit.isProcess && it->second.onWindow) {
            it->second.onWindow(hit.action, hit.handle, hit.name);
        }
    }
}

} // namespace wingman
