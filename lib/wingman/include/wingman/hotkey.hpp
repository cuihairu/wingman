#pragma once

#include "wingman/platform/platform_types.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace wingman {
namespace platform {
class IInput;
}

// Key combination descriptor: main key + Ctrl/Shift/Alt modifier bits.
struct HotkeyCombo {
    platform::KeyCode key = platform::KeyCode::Space;
    bool ctrl = false;
    bool shift = false;
    bool alt = false;
};

// Parse "Ctrl+Shift+A"-style hotkey text (case-insensitive, modifier order
// irrelevant; main key supports A-Z/0-9/F1-F12/named keys such as Space,
// Enter, Esc, arrow keys).
// Invalid text (no main key, duplicate modifier, unknown key name, Win/Meta
// modifier) returns false.
bool parseHotkeyCombo(const std::string& text, HotkeyCombo& out);

// Global hotkey listening (polling v1): a background thread reads global
// keyboard state at a fixed interval and fires the callback once on the rising
// edge when the main key and modifiers are all pressed.
// Cross-platform via IInput (Windows GetAsyncKeyState / Linux XQueryKeymap
// provide global key state; macOS CGEventSourceKeyState is subject to
// accessibility permissions, and real behavior is pending on-device
// verification). Complements the TriggerType::HotkeyPressed foreground polling
// trigger: the latter runs inside TriggerManager polling, while this module
// uses its own thread and supports callback registration.
// Lifetime: the first registration starts polling automatically; when all
// registrations are removed the thread self-checks and exits (the next
// registration restarts it); stop()/destruction stops explicitly and joins.
// Callbacks fire outside the lock and may lag a registration removal by one
// tick (ID is rechecked before firing; removed IDs do not fire).
// Known v1 limitation: a key pressed and released between two polls (shorter
// than the poll interval) may be missed.
class HotkeyManager {
public:
    // Process-wide default instance (used by the script hotkey module and the
    // GUI bridge; a function-local static avoids static initialization order
    // issues). Tests should construct their own instance and inject MockInput.
    static HotkeyManager& defaultInstance();

    // When input is null, platform::defaultSharedInput() is used (tests inject
    // MockInput)
    explicit HotkeyManager(std::shared_ptr<platform::IInput> input = nullptr);
    ~HotkeyManager();

    HotkeyManager(const HotkeyManager&) = delete;
    HotkeyManager& operator=(const HotkeyManager&) = delete;

    // Register a key-combination callback; returns a registration ID
    // (0 = failure: invalid combination or empty callback).
    uint64_t registerHotkey(const HotkeyCombo& combo, std::function<void()> callback);
    uint64_t registerHotkey(const std::string& comboText, std::function<void()> callback);

    // Unregister; returns false if the ID does not exist.
    bool unregister(uint64_t id);

    size_t count() const;

    // Manual polling control (the script module can rely on automatic
    // start/stop via register/unregister)
    void start(uint32_t pollIntervalMs = 30);
    void stop();
    bool isRunning() const;

private:
    struct Entry {
        HotkeyCombo combo;
        std::function<void()> callback;
        bool wasPressed = false;
    };

    void ensureRunning();
    void workerLoop();
    void pollOnce();

    std::shared_ptr<platform::IInput> input_;
    mutable std::mutex mutex_;
    std::unordered_map<uint64_t, Entry> entries_;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<uint32_t> intervalMs_{30};
    uint64_t nextId_ = 1;
};

} // namespace wingman
