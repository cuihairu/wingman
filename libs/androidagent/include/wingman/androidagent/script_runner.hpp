#pragma once

// Android-side Lua script runner (A1, docs/android-agent-design.md §5.2).
//
// Pure C++ + sol2, no Android API dependency: builds and unit-tests directly
// in a desktop environment (libs/lua/tests/script_runner_test.cpp), and the
// Android NDK build compiles the same sources.
//
// Semantics:
//  - one script at a time: start() rejects if a script is already running;
//  - print/wingman.log redirect to the output callback (relayed to the server
//    by AndroidAgent as agent.event "script_output" {scriptId, message}, same
//    fields as desktop);
//  - wingman.sleep(ms) sleeps in slices and checks the stop flag
//    (cooperative interruption points);
//  - stop() sets the stop flag; the instruction-count hook in the script
//    thread forces a luaL_error at the next checkpoint (backstop for
//    infinite loops without sleeps).

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace wingman::platform::android {
class AndroidHostBridge;
}

namespace wingman::android {

class ScriptRunner {
public:
    // line is one line of script output (print args joined with tab per the
    // Lua standard)
    using OutputCallback = std::function<void(const std::string& line)>;

    ScriptRunner() = default;
    ~ScriptRunner();

    ScriptRunner(const ScriptRunner&) = delete;
    ScriptRunner& operator=(const ScriptRunner&) = delete;

    // Async execution: returns true and starts a thread on success; returns
    // false if a script is already running.
    // language only supports "lua" (empty string means lua, per the server's
    // dispatch convention).
    bool start(const std::string& executionId, const std::string& content,
               const std::string& language = "lua");

    // Requests a stop of the current script (idempotent; no-op when no
    // script is running)
    void stop();

    bool isRunning() const { return running_.load(std::memory_order_acquire); }

    // Execution ID of the current/most recent script (unchanged when start
    // fails)
    std::string executionId() const;

    void setOutputCallback(OutputCallback callback);

    // Inject the host bridge (gesture injection + screen capture, A2): set
    // before starting a script; null = only log/sleep are usable (the
    // wingman.input/screen/vision functions still exist but degrade to
    // false/nil, so behavior stays predictable in environments without a
    // host — such as desktop unit tests)
    void setHostBridge(platform::android::AndroidHostBridge* bridge);
    // Template image root directory (relative findImage paths resolve against
    // it; empty = only absolute paths work)
    void setFilesDir(std::string dir);

    // Synchronous execution entry: shared by start()'s internal thread and
    // unit tests.
    // Once stopFlag is set, both sleep checkpoints and the instruction hook
    // interrupt the script; returns whether the script ran to completion
    // (no Lua error, not stopped).
    bool runSync(const std::string& executionId, const std::string& content,
                 const std::string& language, std::atomic<bool>& stopFlag,
                 const OutputCallback& output);

private:
    void threadMain(std::string executionId, std::string content, std::string language);
    void emitLine(const std::string& line);

    std::atomic<bool> running_{false};
    std::atomic<bool> stopFlag_{false};
    std::thread worker_;
    mutable std::mutex executionMutex_;
    std::string executionId_;
    mutable std::mutex outputMutex_;
    OutputCallback output_;
    // Host bridge and template root: set before start(), read-only for the
    // execution thread (ownership lives in jni_bridge / AndroidAgent; this
    // class only observes)
    platform::android::AndroidHostBridge* hostBridge_ = nullptr;
    std::string filesDir_;
};

} // namespace wingman::android
