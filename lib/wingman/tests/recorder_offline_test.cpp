// Platform-independent MacroRecorder state-machine offline test: recordEvent injects events directly to drive
// dedup/persistence/playback/pause-resume end-to-end, without XRecord (under Xvfb the XRecord path
// is covered by RecorderX11E2E.* — EnableContext always fails there; real desktop is manually verified).
// Covers x11_recorder.cpp's six saveToLua event-type branches / saveToJSON / the three loadFromJSON
// error branches / real XTest injection in playback / the Xvfb start-failure path.
#if defined(__linux__) && !defined(__APPLE__)

#include <gtest/gtest.h>
#include "wingman/recorder.hpp"
#include "wingman/platform/input_factory.hpp"

#include <X11/Xlib.h>
#include "platform/linux/x11_display.hpp"  // openX11Display: retries transient accept rejections

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

using wingman::MacroRecorder;
using wingman::RecordedEvent;
using wingman::RecordedEventType;

namespace {

bool x11Available() {
    static const bool cached = [] {
        Display* d = wingman::platform::linux::openX11Display(nullptr);
        if (!d) return false;
        XCloseDisplay(d);
        return true;
    }();
    return cached;
}

std::string readFile(const std::string& path) {
    std::ifstream in(path);
    std::ostringstream oss;
    oss << in.rdbuf();
    return oss.str();
}

RecordedEvent makeEvent(RecordedEventType type, int x = 0, int y = 0,
                        unsigned long ts = 0, int button = 0, int keyCode = 0,
                        const std::string& text = "", int delay = 0) {
    RecordedEvent e;
    e.type = type;
    e.timestamp = ts;
    e.x = x;
    e.y = y;
    e.button = button;
    e.keyCode = keyCode;
    e.text = text;
    e.delay = delay;
    return e;
}

std::string tempPath(const char* tag) {
    char path[96];
    std::snprintf(path, sizeof(path), "%s/wingman_rec_%d_%s",
                  ::testing::TempDir().c_str(), static_cast<int>(::getpid()), tag);
    return path;
}

} // namespace

TEST(MacroRecorderOffline, RecordEventDedupsConsecutiveMoves) {
    MacroRecorder rec;
    EXPECT_EQ(rec.getEventCount(), 0u);

    rec.recordEvent(makeEvent(RecordedEventType::MouseMove, 10, 10));
    rec.recordEvent(makeEvent(RecordedEventType::MouseMove, 20, 20));
    EXPECT_EQ(rec.getEventCount(), 1u);  // consecutive moves are merged/replaced

    rec.recordEvent(makeEvent(RecordedEventType::KeyDown, 0, 0, 5, 0, 65));
    EXPECT_EQ(rec.getEventCount(), 2u);

    rec.recordEvent(makeEvent(RecordedEventType::MouseMove, 30, 30));
    EXPECT_EQ(rec.getEventCount(), 3u);  // the move's predecessor is a KeyDown, so no dedup

    rec.clear();
    EXPECT_EQ(rec.getEventCount(), 0u);
}

TEST(MacroRecorderOffline, SaveToLuaEmitsAllEventTypes) {
    MacroRecorder rec;
    rec.recordEvent(makeEvent(RecordedEventType::MouseMove, 100, 200));
    rec.recordEvent(makeEvent(RecordedEventType::MouseClick, 100, 200, 10, 1));
    rec.recordEvent(makeEvent(RecordedEventType::Scroll, 100, 200, 20, 0, 0, "", 3));
    rec.recordEvent(makeEvent(RecordedEventType::KeyDown, 0, 0, 30, 0, 65));
    rec.recordEvent(makeEvent(RecordedEventType::Type, 0, 0, 40, 0, 0, "hi", 5));
    rec.recordEvent(makeEvent(RecordedEventType::Delay, 0, 0, 50, 0, 0, "", 100));

    const auto path = tempPath("lua");
    ASSERT_TRUE(rec.saveToLua(path));
    const std::string lua = readFile(path);
    EXPECT_NE(lua.find("input.move(100, 200)"), std::string::npos);
    EXPECT_NE(lua.find("input.click(100, 200, 1)"), std::string::npos);
    EXPECT_NE(lua.find("input.scroll(100, 200, 3)"), std::string::npos);
    EXPECT_NE(lua.find("input.key(65)"), std::string::npos);
    EXPECT_NE(lua.find("input.type(\"hi\", 5)"), std::string::npos);
    EXPECT_NE(lua.find("util.sleep(100)"), std::string::npos);
    std::remove(path.c_str());

    // Unwritable path returns false gracefully
    EXPECT_FALSE(rec.saveToLua("/nonexistent-dir-wm/macro.lua"));
}

TEST(MacroRecorderOffline, SaveLoadJsonRoundtripAndErrorBranches) {
    MacroRecorder rec;
    rec.recordEvent(makeEvent(RecordedEventType::MouseMove, 5, 6, 100));
    rec.recordEvent(makeEvent(RecordedEventType::KeyDown, 0, 0, 200, 0, 66, "", 7));

    const auto path = tempPath("json");
    ASSERT_TRUE(rec.saveToJSON(path));
    EXPECT_NE(readFile(path).find("\"keyCode\": 66"), std::string::npos);

    MacroRecorder loaded;
    ASSERT_TRUE(loaded.loadFromJSON(path));
    EXPECT_EQ(loaded.getEventCount(), 2u);

    const auto path2 = tempPath("json2");
    ASSERT_TRUE(loaded.saveToJSON(path2));
    EXPECT_EQ(readFile(path), readFile(path2));  // round-trip fidelity
    std::remove(path.c_str());
    std::remove(path2.c_str());

    // Three error branches: missing file / invalid JSON / missing events array
    EXPECT_FALSE(loaded.loadFromJSON("/nonexistent-wm/rec.json"));
    const auto bad = tempPath("bad");
    { std::ofstream out(bad); out << "{not valid json"; }
    EXPECT_FALSE(loaded.loadFromJSON(bad));
    { std::ofstream out(bad); out << "{\"other\": []}"; }
    EXPECT_FALSE(loaded.loadFromJSON(bad));
    std::remove(bad.c_str());

    EXPECT_FALSE(rec.saveToJSON("/nonexistent-dir-wm/rec.json"));
}

TEST(MacroRecorderOffline, PauseResumeAndEmptyPlayback) {
    MacroRecorder rec;
    EXPECT_FALSE(rec.isRecording());
    EXPECT_FALSE(rec.isPaused());

    rec.pause();
    EXPECT_TRUE(rec.isPaused());
    rec.resume();
    EXPECT_FALSE(rec.isPaused());

    // Playback with no events returns immediately (does not touch the input subsystem)
    rec.playback(100, 1);
    EXPECT_EQ(rec.getEventCount(), 0u);
}

TEST(MacroRecorderOffline, PlaybackInjectsThroughXTest) {
    if (!x11Available()) {
        GTEST_SKIP() << "X display unavailable";
    }
    MacroRecorder rec;
    rec.recordEvent(makeEvent(RecordedEventType::MouseMove, 320, 240));
    rec.recordEvent(makeEvent(RecordedEventType::KeyDown, 0, 0, 0, 0, 0));  // placeholder prevents move merging
    rec.recordEvent(makeEvent(RecordedEventType::MouseMove, 640, 480));
    ASSERT_EQ(rec.getEventCount(), 3u);
    rec.playback(100, 1);  // identical timestamps → no sleep

    // The end position is really injected (Xvfb XQueryPointer read-back position is trustworthy; the button
    // mask is not, so only moves are injected)
    auto input = wingman::platform::createDefaultInput();
    ASSERT_NE(input, nullptr);
    const auto pos = input->getMousePosition();
    EXPECT_LE(std::abs(pos.x - 640), 2);
    EXPECT_LE(std::abs(pos.y - 480), 2);
}

TEST(MacroRecorderOffline, EmitsRecordedAndStateEvents) {
    // Recorded event-stream export + unified event source for state events: recordEvent → macro.recorded (one per event),
    // pause/resume/playback → macro.state (source "macro").
    wingman::EventHub& hub = wingman::EventHub::instance();
    std::mutex mutex;
    std::vector<std::string> recordedTypes;
    std::vector<std::string> states;
    const uint64_t subRec = hub.subscribe("macro.recorded", [&](const wingman::EventMessage& msg) {
        std::lock_guard<std::mutex> lock(mutex);
        recordedTypes.push_back(msg.payload.value("type", ""));
    });
    const uint64_t subState = hub.subscribe("macro.state", [&](const wingman::EventMessage& msg) {
        std::lock_guard<std::mutex> lock(mutex);
        states.push_back(msg.payload.value("state", ""));
    });
    ASSERT_NE(subRec, 0u);
    ASSERT_NE(subState, 0u);

    MacroRecorder rec;
    rec.recordEvent(makeEvent(RecordedEventType::MouseMove, 10, 10, 0));
    rec.recordEvent(makeEvent(RecordedEventType::KeyDown, 0, 0, 5, 0, 65));
    rec.pause();
    rec.resume();
    rec.playback(100, 1);  // with events → emit playing + stopped (no input injection side effects: moves have no coordinate delta)

    hub.unsubscribe(subRec);
    hub.unsubscribe(subState);

    std::lock_guard<std::mutex> lock(mutex);
    ASSERT_EQ(recordedTypes.size(), 2u);
    EXPECT_EQ(recordedTypes[0], "mouse_move");
    EXPECT_EQ(recordedTypes[1], "key_down");
    // State sequence: paused → recording → playing → stopped
    ASSERT_GE(states.size(), 4u);
    EXPECT_EQ(states[0], "paused");
    EXPECT_EQ(states[1], "recording");
    EXPECT_EQ(states[2], "playing");
    EXPECT_EQ(states[3], "stopped");
}

TEST(MacroRecorderOffline, StartFailsGracefullyWithoutRecordExtension) {
    MacroRecorder rec;
    rec.start();
    if (rec.isRecording()) {
        // Real desktop (with the RECORD extension): the positive path is manually verified by RecorderX11E2E.*,
        // here we only ensure stop is idempotent and converges
        rec.stop();
        GTEST_SKIP() << "RECORD extension available (real desktop) — e2e case covers it";
    }
    // Xvfb: XRecordCreateContext fails → gracefully returns to the not-recording state
    EXPECT_FALSE(rec.isRecording());
    rec.stop();  // stop is idempotent when not recording
    EXPECT_EQ(rec.getEventCount(), 0u);
}

#endif // __linux__ && !__APPLE__
