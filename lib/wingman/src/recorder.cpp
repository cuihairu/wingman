#include "wingman/recorder.hpp"

#include "wingman/platform/input_factory.hpp"
#include <nlohmann/json.hpp>

#include <fstream>
#include <chrono>
#include <thread>

namespace wingman {

namespace {

platform::IInput& getInput() {
    static std::shared_ptr<platform::IInput> input = platform::defaultSharedInput();
    return *input;
}

void sleepMs(unsigned long milliseconds) {
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

platform::MouseButton toPlatformMouseButton(int button) {
    return static_cast<platform::MouseButton>(button);
}

} // namespace

// -- Platform-independent state machine and export/playback. Three platform implementations
// each duplicated this logic and drifted (win32/cocoa took a locked snapshot before export,
// x11 read m_events directly; recordEvent's emit also diverged into locked/unlocked forms).
// This is the single implementation: export and playback both use a locked snapshot;
// recordEvent deduplicates and stores under the lock, then emits outside it (the callback
// may re-enter this class to take a snapshot).
// Platform capture start/stop and platform state stay in src/platform/{win,linux,mac}/.

void MacroRecorder::pause() {
    m_paused.store(true, std::memory_order_relaxed);
    emitMacroState("paused");
}

void MacroRecorder::resume() {
    m_paused.store(false, std::memory_order_relaxed);
    emitMacroState("recording");
}

void MacroRecorder::clear() {
    std::lock_guard<std::mutex> lock(m_eventMutex);
    m_events.clear();
}

// Take a snapshot copy of the events under the lock for later lock-free processing (file I/O, playback sleeps, etc.)
std::vector<RecordedEvent> MacroRecorder::getEventsSnapshot() const {
    std::lock_guard<std::mutex> lock(m_eventMutex);
    return m_events;
}

size_t MacroRecorder::getEventCount() const {
    std::lock_guard<std::mutex> lock(m_eventMutex);
    return m_events.size();
}

bool MacroRecorder::saveToLua(const std::string& filepath) const {
    const auto events = getEventsSnapshot();

    std::ofstream file(filepath);
    if (!file.is_open()) return false;

    file << "-- Wingman Macro Recording Script\n";
    file << "-- Recorded " << events.size() << " events\n\n";

    file << "util.log(\"Starting macro playback...\")\n";
    file << "local startTime = util.getTime()\n\n";

    for (const auto& event : events) {
        switch (event.type) {
            case RecordedEventType::MouseMove:
                file << "input.move(" << event.x << ", " << event.y << ")\n";
                break;

            case RecordedEventType::MouseClick:
                file << "input.click(" << event.x << ", " << event.y << ", " << event.button << ")\n";
                break;

            case RecordedEventType::Scroll:
                file << "input.scroll(" << event.x << ", " << event.y << ", " << event.delay << ")\n";
                break;

            case RecordedEventType::KeyDown:
                file << "input.key(" << event.keyCode << ")\n";
                break;

            case RecordedEventType::Type:
                file << "input.type(\"" << event.text << "\", " << event.delay << ")\n";
                break;

            case RecordedEventType::Delay:
                file << "util.sleep(" << event.delay << ")\n";
                break;

            default:
                break;
        }
    }

    file << "\nutil.log(\"Macro playback completed!\")\n";

    return true;
}

bool MacroRecorder::saveToJSON(const std::string& filepath) const {
    const auto events = getEventsSnapshot();

    std::ofstream file(filepath);
    if (!file.is_open()) return false;

    file << "{\n";
    file << "  \"events\": [\n";

    for (size_t i = 0; i < events.size(); ++i) {
        const auto& event = events[i];
        file << "    {\n";
        file << "      \"type\": " << static_cast<int>(event.type) << ",\n";
        file << "      \"timestamp\": " << event.timestamp << ",\n";
        file << "      \"x\": " << event.x << ",\n";
        file << "      \"y\": " << event.y << ",\n";
        file << "      \"button\": " << event.button << ",\n";
        file << "      \"keyCode\": " << event.keyCode << ",\n";
        file << "      \"delay\": " << event.delay << "\n";
        file << "    }" << (i < events.size() - 1 ? "," : "") << "\n";
    }

    file << "  ]\n";
    file << "}\n";

    return true;
}

bool MacroRecorder::loadFromJSON(const std::string& filepath) {
    std::ifstream file(filepath);
    if (!file.is_open()) return false;

    try {
        nlohmann::json j;
        try {
            file >> j;
        } catch (const nlohmann::json::parse_error&) {
            return false;
        } catch (const nlohmann::json::type_error&) {
            return false;
        } catch (...) {
            return false;
        }

        if (!j.contains("events") || !j["events"].is_array()) {
            return false;
        }

        // Parse into a local vector first, then assign under the lock in one go, keeping the critical section short.
        std::vector<RecordedEvent> loaded;
        for (const auto& eventJson : j["events"]) {
            RecordedEvent event;
            event.type = static_cast<RecordedEventType>(eventJson.value("type", 0));
            event.timestamp = eventJson.value("timestamp", 0);
            event.x = eventJson.value("x", 0);
            event.y = eventJson.value("y", 0);
            event.button = eventJson.value("button", 0);
            event.keyCode = eventJson.value("keyCode", 0);
            event.delay = eventJson.value("delay", 0);
            event.text = eventJson.value("text", "");

            loaded.push_back(event);
        }

        {
            std::lock_guard<std::mutex> lock(m_eventMutex);
            m_events = std::move(loaded);
        }

        return true;
    } catch (...) {
        return false;
    }
}

void MacroRecorder::playback(int speed, int repeat) const {
    const auto events = getEventsSnapshot();
    if (events.empty()) return;

    emitMacroState("playing");

    for (int r = 0; r < repeat; ++r) {
        unsigned long lastTimestamp = events[0].timestamp;

        for (const auto& event : events) {
            unsigned long delay = (event.timestamp - lastTimestamp) * 100 / speed;
            if (delay > 0) {
                sleepMs(delay);
            }

            switch (event.type) {
                case RecordedEventType::MouseMove:
                    getInput().mouseMove(event.x, event.y);
                    break;

                case RecordedEventType::MouseClick:
                    getInput().mouseMove(event.x, event.y);
                    getInput().mouseClick(toPlatformMouseButton(event.button));
                    break;

                case RecordedEventType::Scroll:
                    getInput().mouseMove(event.x, event.y);
                    getInput().mouseWheel(event.delay);
                    break;

                case RecordedEventType::KeyDown:
                    getInput().keyPress(static_cast<platform::KeyCode>(event.keyCode));
                    break;

                case RecordedEventType::Type:
                    getInput().textInput(event.text);
                    if (event.delay > 0) {
                        sleepMs(static_cast<unsigned long>(event.delay));
                    }
                    break;

                default:
                    break;
            }

            lastTimestamp = event.timestamp;
        }
    }

    emitMacroState("stopped");
}

void MacroRecorder::recordEvent(const RecordedEvent& event) {
    {
        std::lock_guard<std::mutex> lock(m_eventMutex);
        if (!m_events.empty() && event.type == RecordedEventType::MouseMove) {
            if (m_events.back().type == RecordedEventType::MouseMove) {
                m_events.back() = event;
                return;
            }
        }

        m_events.push_back(event);
    }

    // Recorded event stream export: every stored event emits macro.recorded synchronously (source "macro").
    // This is the only spot (a deduplicated MouseMove returns early and does not emit a jitter event of the same type).
    // The emit runs outside the lock: a callback may re-enter getEventCount/saveToLua to take a snapshot,
    // so an in-lock emit would self-deadlock. This function runs on the hook/tap thread and emit runs
    // subscriber callbacks synchronously -- script-side non-thread-safe callables carry the same
    // constraint as systemwatch.
    EventHub::instance().emit("macro.recorded", {
        {"type", recordedEventTypeName(event.type)},
        {"x", event.x},
        {"y", event.y},
        {"keyCode", event.keyCode},
        {"timestamp", event.timestamp},
    }, "macro");
}

} // namespace wingman
