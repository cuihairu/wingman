#pragma once

// Android-side trigger engine (A2 extension, docs/android-agent-design.md;
// development-todo "trigger system working on-device (timer/pixel triggers)").
// Aligns with the desktop SmartTriggerManager vocabulary and semantics —
// actions run only when all conditions are met, checkInterval polling,
// maxTriggers self-stop, conditions/actions as declarative data (no Lua state
// held) — but implemented in an Android-native shape:
//
//  - a single watch thread iterates over all started triggers (device
//    friendly: avoids one thread per trigger);
//  - at most one frame is captured per trigger per round (bitmap-first, same
//    posture as the A2 color-find API); condition evaluation goes through
//    ImageAnalyzer (color_*) and direct pixel reads (pixel_changed); timer
//    conditions use a steady-clock edge (met again only after timerMs elapses
//    since the last time it was met);
//  - actions go straight through AndroidHostBridge (tap/long_press/swipe/
//    stop); a null bridge or failed frame capture makes the round count as
//    not met (degrade without crashing, same posture as the A2 API);
//  - process-level singleton: after a script exits, triggers keep watching
//    inside the service process (matching the desktop
//    SmartTriggerManager::instance() singleton semantics). The bridge's
//    lifetime is owned by the host; the host must stopAll before tearing the
//    bridge down (see development-todo real-device verification ⚠️).

#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "platform/android/android_host_bridge.hpp"
#include "wingman/vision/image_analyzer.hpp"

namespace wingman::android {

enum class TriggerConditionType {
    ColorFound,     // Color found within the region
    ColorNotFound,  // Color disappeared from the region
    PixelChanged,   // Sample point color changed beyond tolerance vs. last frame
    Timer,          // timerMs elapsed since last met (edge-triggered: one meet counts once)
};

enum class TriggerActionType {
    Tap,        // Tap at (x, y)
    LongPress,  // Long press at (x, y, durationMs)
    Swipe,      // Swipe from (x1, y1) to (x2, y2, durationMs)
    Stop,       // Stop this trigger (self-stop)
};

struct TriggerCondition {
    TriggerConditionType type = TriggerConditionType::ColorFound;
    Color color;                 // color_found / color_not_found / pixel_changed
    int tolerance = 10;          // Color tolerance (0-255)
    Rect region;                 // color_* search region (empty = full screen)
    int x = 0;                   // pixel_changed sample point
    int y = 0;
    int timerMs = 0;             // timer interval

    // Runtime state (written exclusively by the watch thread, copied out under
    // the lock when checking)
    bool hasPrevColor = false;
    Color prevColor;
    int64_t lastMetMs = 0;       // steady ms; 0 = never met
};

struct TriggerAction {
    TriggerActionType type = TriggerActionType::Tap;
    int x = 0;
    int y = 0;
    int x2 = 0;
    int y2 = 0;
    int durationMs = 0;          // long_press / swipe duration
};

struct TriggerDef {
    std::string name;
    int checkIntervalMs = 500;   // Polling interval (<50 clamps to 50 to avoid busy-wait)
    int maxTriggers = 0;         // 0 = unlimited; self-stops once reached (running=false)
    std::vector<TriggerCondition> conditions;
    std::vector<TriggerAction> actions;
};

class AndroidTriggerManager {
public:
    static AndroidTriggerManager& instance();
    ~AndroidTriggerManager();

    AndroidTriggerManager(const AndroidTriggerManager&) = delete;
    AndroidTriggerManager& operator=(const AndroidTriggerManager&) = delete;

    // Host bridge (shared by the watch thread and action execution; null =
    // register only, never fire — degrade semantics)
    void setBridge(platform::android::AndroidHostBridge* bridge);

    // Register a trigger; returns false if a trigger of the same name already
    // exists (remove it first, then add)
    bool add(const TriggerDef& def);
    bool remove(const std::string& name);
    // start is idempotent on an already-running trigger (returns true);
    // returns false for an unknown name
    bool start(const std::string& name);
    bool stop(const std::string& name);
    // Returns the number of triggers whose state actually changed
    int startAll();
    int stopAll();

    bool isRunning(const std::string& name) const;
    // Number of fires; returns -1 for an unknown name
    int getTriggerCount(const std::string& name) const;
    // Total number of registered triggers
    int count() const;

private:
    AndroidTriggerManager();

    // The atomic members delete the implicit copy; copy by value explicitly
    // (same treatment as the desktop ScriptInfo) to preserve map value
    // semantics and watch-thread snapshot copying
    struct Entry {
        TriggerDef def;
        std::atomic<bool> running{false};
        std::atomic<int> fireCount{0};
        // Time of start (first timing baseline for timer conditions; steady ms)
        int64_t startedAtMs = 0;
        // Time of last check (checkIntervalMs polling gate; 0 = never checked)
        int64_t lastCheckedMs = 0;

        Entry() = default;
        Entry(const Entry& other)
            : def(other.def),
              running(other.running.load(std::memory_order_acquire)),
              fireCount(other.fireCount.load(std::memory_order_acquire)),
              startedAtMs(other.startedAtMs),
              lastCheckedMs(other.lastCheckedMs) {}
    };

    void ensureWatchThread();
    void watchLoop();
    // Copies out the entries to check (including runtime condition state)
    // under the lock; evaluation and execution happen outside the lock
    std::vector<Entry> snapshotActive() const;
    void commitState(const std::string& name, const Entry& evaluated);

    static int64_t nowMs();

    mutable std::mutex mutex_;
    std::map<std::string, Entry> triggers_;
    platform::android::AndroidHostBridge* bridge_ = nullptr;

    std::atomic<bool> watchStop_{false};
    std::thread watchThread_;
    std::condition_variable wake_;
    std::mutex wakeMutex_;
};

} // namespace wingman::android
