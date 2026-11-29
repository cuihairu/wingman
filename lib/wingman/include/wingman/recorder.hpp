#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <atomic>
#include <memory>
#include <mutex>

#include "wingman/event.hpp"

namespace wingman {

// Recorded event type
enum class RecordedEventType {
    MouseMove,
    MouseClick,
    MouseDown,
    MouseUp,
    Scroll,
    KeyDown,
    KeyUp,
    Type,
    Delay,
};

struct RecordedEvent {
    RecordedEventType type;
    uint64_t timestamp;    // Event timestamp
    int x, y;              // Mouse position
    int button;            // Mouse button
    int keyCode;           // Key code
    std::string text;      // Input text
    int delay;             // Delay time
};

// RecordedEventType → event payload string (used by macro.recorded events)
inline const char* recordedEventTypeName(RecordedEventType type) {
    switch (type) {
        case RecordedEventType::MouseMove:  return "mouse_move";
        case RecordedEventType::MouseClick: return "mouse_click";
        case RecordedEventType::MouseDown:  return "mouse_down";
        case RecordedEventType::MouseUp:    return "mouse_up";
        case RecordedEventType::Scroll:     return "scroll";
        case RecordedEventType::KeyDown:    return "key_down";
        case RecordedEventType::KeyUp:      return "key_up";
        case RecordedEventType::Type:       return "type";
        case RecordedEventType::Delay:      return "delay";
    }
    return "unknown";
}

// Macro state events are dispatched uniformly to wingman.event (source "macro"): all three platform recorder
// implementations share this inline helper to avoid duplicating emit code in each file. state ∈ idle/recording/paused/
// playing/stopped. Note emit runs subscriber callbacks synchronously — state points are triggered by the script calling
// thread or its internal worker thread, and non-thread-safe script-side callables have the same constraints as systemwatch.
inline void emitMacroState(const char* state) {
    EventHub::instance().emit("macro.state", {{"state", state}}, "macro");
}

// Macro recorder: platform-independent logic for event storage/deduplication/export/playback is unified in src/recorder.cpp
// (the three platform implementations once each had their own copies and had drifted: win32/cocoa snapshot under lock,
// x11 unlocked direct reads). Platform capture (Win low-level hook thread / Linux XRecord / macOS event tap) and
// platform state live in Impl, fully defined in src/platform/{win,linux,mac}/*_recorder.cpp; the header contains
// no platform macros (last entry in the platform boundary guard allowlist).
class MacroRecorder {
public:
    MacroRecorder();
    ~MacroRecorder();

    MacroRecorder(const MacroRecorder&) = delete;
    MacroRecorder& operator=(const MacroRecorder&) = delete;

    // Start/Stop recording (platform capture: install/remove hooks, event tap, XRecord context)
    void start();

    // Stop recording
    void stop();

    // Pause recording
    void pause();
    void resume();

    // Clear recording
    void clear();

    // Save recording as Lua script
    bool saveToLua(const std::string& filepath) const;

    // Save recording as JSON
    bool saveToJSON(const std::string& filepath) const;

    // Load recording
    bool loadFromJSON(const std::string& filepath);

    // Playback recording
    void playback(int speed = 100, int repeat = 1) const;

    // Get recording state
    bool isRecording() const { return m_recording.load(std::memory_order_relaxed); }
    bool isPaused() const { return m_paused.load(std::memory_order_relaxed); }
    size_t getEventCount() const;

    // Platform callbacks use these accessors from free functions.
    void recordEvent(const RecordedEvent& event);
    uint64_t getStartTime() const { return m_startTime; }

private:
    // Take a snapshot copy of the events (under lock) for const methods to do I/O / playback outside the lock
    std::vector<RecordedEvent> getEventsSnapshot() const;

    std::vector<RecordedEvent> m_events;
    std::atomic<bool> m_recording{false};
    std::atomic<bool> m_paused{false};
    uint64_t m_startTime{0};
    // Protects m_events (written by the hook thread, read/written by other threads).
    mutable std::mutex m_eventMutex;

    // Platform state and platform capture logic (hook handles/thread, XRecord context, event tap, etc.).
    // The complete type is visible only in the platform implementation files; construction/destruction live there too
    // (unique_ptr destruction needs the complete type). Event callbacks come back through the public API
    // (isRecording/recordEvent etc.), so Impl does not need to be a friend.
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace wingman
