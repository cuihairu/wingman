#pragma once
// Coverage gaps in the runtime local control plane (GUI <-> runtime: local IPC + RPC handler layer).
// Baseline: script_handler 95 lines 0%, macro_handler 44 lines 0%, config_handler
// 15 lines 0%, local_ipc_server 168 lines 0%, event_log_sink 18 lines 0% - these sources were
// already compiled into runtime_tests but had no test drivers. This file fills in:
//   * script.*: real StandaloneMode + real Lua script lifecycle (including error envelopes)
//   * macro.*: regression guards for two real defects - divide-by-zero at speed=0 / unsigned underflow hang at negative speed
//   * config.* / events.drain / system.* (provider injection and toggle/pauseAll branches)
//   * EventLogSink: level filtering + 4096 truncation
//   * LocalIpcServer: real UnixSocket loopback (start -> request/response -> disconnect -> reconnect -> stop)
// Platform/environment notes (assumptions):
//   1) The LocalIpcServer loopback is compiled only on Unix (Linux/macOS): Windows NamedPipe
//      endpoint naming/accept semantics cannot be verified on Linux, so this group is not compiled under _WIN32;
//      dispatcher-level handler tests run on all platforms.
//   2) Successful pause/resume of a running script depends on cooperative pause in the script engine (in scope for
//      real-machine observation, already tracked in todo.md); only deterministic error-envelope paths are covered here.
//   3) macro.start depends on platform hooks (X11/Win32/Cocoa); whether recording takes effect varies by environment,
//      so only envelope success and state consistency are asserted, not that recording must be true.
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "wingman/lua/lua_script_engine.hpp"

#include "wingman/runtime/standalone_mode.hpp"
#include "wingman/runtime/runtime_context.hpp"
#include "wingman/runtime/event_log_sink.hpp"
#include "wingman/runtime/rpc/system_handler.hpp"
#include "wingman/runtime/rpc/config_handler.hpp"
#include "wingman/runtime/rpc/macro_handler.hpp"
#include "wingman/runtime/rpc/event_handler.hpp"
#include "wingman/runtime/local_ipc_server.hpp"
#include "wingman/rpc/script_handler.hpp"
#include "wingman/agentcore/event_buffer.hpp"
#include "wingman/ipc/ipc_factory.hpp"

#include <spdlog/logger.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

using json = nlohmann::json;
using wingman::runtime::StandaloneMode;
using wingman::runtime::StandaloneModeConfig;
using wingman::rpc::RpcDispatcher;

namespace fs = std::filesystem;

// Under ctest -j each case runs in its own concurrent process; per-process static counters overlap across
// processes, so deterministic directory names collide - an earlier teardown's remove_all can delete a directory
// still in use, and a later bind() fails with ENOENT. Mixing in the pid keeps concurrent processes' temp dirs distinct.
inline int processId() {
#if defined(_WIN32)
    return _getpid();
#else
    return getpid();
#endif
}

// Process-unique temporary paths (shared by sockets/scripts/macro files; pid in name + per-process incrementing counter)
inline std::string tempPath(const std::string& tag) {
    static std::atomic<int> seq{0};
    static const auto base = fs::temp_directory_path();
    static const auto pid = std::to_string(processId());
    return (base / ("wm-rpcipc-" + tag + "-" + pid + "-" +
                    std::to_string(seq.fetch_add(1)) + ".tmp"))
        .string();
}

// Dispatch one RPC request and parse the response envelope {type, id, data}
inline json dispatchCall(RpcDispatcher& dispatcher, const std::string& method,
                  const json& params = json::object()) {
    const json request = {
        {"type", "call"}, {"id", "t"}, {"method", method}, {"params", params}};
    return json::parse(dispatcher.dispatch(request.dump()));
}

inline void clearEventBuffer() { wingman::runtime::EventBuffer::instance().clear(); }

inline std::vector<wingman::runtime::IpcEvent> drainEventBuffer() {
    return wingman::runtime::EventBuffer::instance().drain(5000);
}
// Build a side-effect-free event macro consumable by playback: type=Delay(8) takes the switch
// default branch and injects no input; adjacent timestamps 0/1 mean a single pass takes just 100ms with speed
// clamped to 1, while before the fix speed=0 caused divide-by-zero and negative speed caused an unsigned-underflow hang.
inline std::string writeTwoTickMacro(const std::string& path) {
    std::ofstream file(path);
    file << "{\"events\":["
         << "{\"type\":8,\"timestamp\":0,\"delay\":0},"
         << "{\"type\":8,\"timestamp\":1,\"delay\":0}]}";
    return path;
}


