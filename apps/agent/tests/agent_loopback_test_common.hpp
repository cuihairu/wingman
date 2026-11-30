#pragma once
// Agent main class (agent.cpp) coverage-gap closure.
// Coverage baseline: agent.cpp at 297 lines, 0% — the runtime's orchestration
// core (initialize capability branches / start assembly / applyRemoteConfig hot
// rebuild / handleRemoteCommand full command surface) was only compiled
// indirectly with no test driving it. This file fills three areas:
//   * AgentLifecycleTest (all platforms): pure API — capability-derived
//     component matrix, first-run config-file default writes,
//     applyRemoteConfig full error-string matrix (including the two failure legs
//     of a mid-run rebuild), start/stop/shutdown lifecycle
//   * AgentLoopbackTest (POSIX): local IPC loopback under Agent::start() real
//     wiring (XDG_RUNTIME_DIR redirected to a per-case private directory,
//     system.*/config.* full chain) and agentcore protocol loopback (TcpServer
//     registration handshake + remote command round-trip + EventBuffer remote
//     forwarding filter)
// Defect regression pins (two, both root-caused after being exposed by cases in
// this file):
//   1) Agent::shutdown originally did not detach the EventBuffer remote sink
//      (lambda captures `this`); after the Agent was destroyed the
//      process-level singleton still held a dangling callback, and any later
//      push was UB — setRemoteSink(nullptr) has since been added in shutdown,
//      pinned by ShutdownClearsRemoteEventSink.
//   2) system.shutdown's remote command originally ran stop() synchronously
//      inline on the command callback thread — self-deadlock against the
//      RemoteClient message-handling thread (EDEADLK), so the ack could never be
//      sent — now acks first and hands stop off to a dedicated thread, pinned by
//      SystemShutdownCommandStopsAgent.
//
// Platform/environment notes (assumptions):
//   1) The loopback group only compiles on Unix: the XDG_RUNTIME_DIR endpoint
//      redirection and UnixSocket channel are POSIX primitives; the Windows
//      NamedPipe default endpoint ("wingman" global name) semantics cannot be
//      verified on Linux, so this group is not compiled under _WIN32. The pure
//      API group runs on all platforms.
//   2) The stop_script success leg (agent.cpp stopScript==true branch) requires
//      the script to be in running/paused/starting state and depends on the
//      engine's cooperative stop — same as rpc_ipc_test's pause/resume, this
//      falls under real-machine observation (existing todo.md entry); here we
//      only cover the three deterministic error legs: missing parameter /
//      unknown id / StandaloneMode missing.
//   3) screenshot.capture's dispatcher-nullptr defensive branch is unreachable
//      via the public API (initRemoteClient always builds a dispatcher, and
//      applyRemoteConfig is wholesale replacement); the with-dispatcher leg is
//      driven by trigger.* equivalently (same dispatchViaRpcDispatcher);
//      dispatchViaRpcDispatcher's catch branch is likewise unreachable
//      (RpcDispatcher::dispatch internally catches handler exceptions, the
//      normal path only returns an error envelope) — the margin is logged as
//      an unattributable/defensive branch.
//   4) scriptStateToString's running/paused/stopped branches need a long-lived
//      running script and cooperative stop (same as note 2), so no fabricated
//      cases; loaded/error are covered by deterministic cases.
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <asio.hpp>

#include "wingman/runtime/agent.hpp"
#include "wingman/runtime/standalone_mode.hpp"
#include "wingman/agentcore/event_buffer.hpp"
#include "wingman/agentcore/remote_client_config.hpp"
#include "wingman/transport/transport.hpp"
#include "wingman/lua/lua_script_engine.hpp"
#include "wingman/ipc/ipc_factory.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

using json = nlohmann::json;
using Agent = wingman::runtime::Agent;
using wingman::runtime::AgentConfig;
using wingman::runtime::EventBuffer;
using wingman::runtime::RunCapability;
using wingman::runtime::RunMode;
using wingman::transport::Message;
using wingman::transport::MessagePtr;
using wingman::transport::MessageType;
using wingman::transport::TcpServerPtr;
using wingman::transport::createTcpServer;
using namespace std::chrono_literals;

namespace fs = std::filesystem;

// Under ctest -j each case runs as an independent concurrent process: in-process
// static sequence numbers can collide across processes, so deterministic
// directory names clash — a finishing process's remove_all tears down the whole
// tree including a directory still in use, and the other process's socket bind
// fails with ENOENT. Mixing in the pid keeps concurrent processes' temp
// directories apart.
inline int processId() {
#if defined(_WIN32)
    return _getpid();
#else
    return getpid();
#endif
}

// Process-unique temp path (shared by config files / scripts / XDG private
// directory; pid mixed into the name + in-process sequence increments)
inline std::string tempPath(const std::string& tag) {
    static std::atomic<int> seq{0};
    static const auto base = fs::temp_directory_path();
    static const auto pid = std::to_string(processId());
    return (base / ("wm-agent-loop-" + tag + "-" + pid + "-" +
                    std::to_string(seq.fetch_add(1)) + ".tmp"))
        .string();
}

// Pick a free port (bound then released immediately); for "unreachable" cases an
// RST arrives far sooner than an unrouted wait — same pattern as the agentcore
// tests' findFreePort
inline int findFreePort() {
    asio::io_context io;
    asio::ip::tcp::acceptor acceptor(io);
    asio::ip::tcp::endpoint endpoint(asio::ip::make_address("127.0.0.1"), 0);
    acceptor.open(endpoint.protocol());
    acceptor.bind(endpoint);
    const auto port = acceptor.local_endpoint().port();
    acceptor.close();
    return static_cast<int>(port);
}

inline std::string writeScriptFile(const std::string& name, const std::string& body) {
    const auto path = fs::path(tempPath(name));
    std::ofstream file(path);
    file << body;
    return path.string();
}

// Capability config shared by the pure-API suite: LocalIpc is always explicitly
// disabled — the default endpoint would bind wingman.sock under the real
// XDG/TMP paths, colliding with a production runtime possibly running on the
// machine under test.
inline AgentConfig makeApiConfig(bool remote, bool standalone) {
    AgentConfig config;
    config.enableRemote = remote;
    config.enableLocalIpc = false;
    config.enableStandaloneScript = standalone;
    if (remote) {
        config.remoteClient.serverIp = "127.0.0.1";
        config.remoteClient.serverPort = findFreePort();
        config.remoteClient.reconnectInterval = 1;
        config.remoteClient.maxReconnectInterval = 1;
    }
    return config;
}


