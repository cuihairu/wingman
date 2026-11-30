#pragma once

// Android Agent wiring layer (A1, docs/android-agent-design.md §5.2).
//
// Composes two existing capabilities:
//  - runtime::RemoteClient (reuses the desktop runtime: reconnection/outbox/
//    heartbeat/register are ready-made)
//  - ScriptRunner (this directory, the sol2 executor)
//
// Responsibilities: register identity (agentId/hostname/platform/capabilities), command
// dispatch (run_script/stop_script), and script log relay (agent.event "script_output"
// with fields matching the desktop: scriptId/message/level; the server persists into
// ExecutionLog and forwards to the Dashboard, requiring no Dashboard changes).
//
// This layer never touches JNI: jni_bridge.cpp is the only JNIEnv translation layer.

#include <memory>
#include <mutex>
#include <string>

#include "platform/android/android_host_bridge.hpp"
#include "wingman/agentcore/remote_client.hpp"
#include "wingman/androidagent/script_runner.hpp"

namespace wingman::rpc {
class RpcDispatcher;
}

namespace wingman::android {

class AndroidAgent {
public:
    struct Config {
        std::string serverIp = "127.0.0.1";
        int serverPort = 8888;
        std::string agentId;    // empty: RemoteClient auto-generates
        std::string hostname;   // empty: use the system hostname
        std::string platform = "android";
        // Additional registration fields as a JSON object string (may be empty),
        // e.g. {"apiLevel":34,"abi":"arm64-v8a"}, merged into the capabilities key
        // of agent.register
        std::string capabilitiesJson;
        // Registration auth token (may be empty; required when the server enables
        // auth via WINGMAN_AGENT_TOKENS, see docs/agent-token-auth-design.md §4.2)
        std::string authToken;
        // challenge-response registration auth (A3-P2 §6.1; off by default = P1 plaintext
        // compatibility). When enabled, registration carries challenge:true and the
        // plaintext token never goes over the wire
        bool useChallengeAuth = false;
        // Template image root directory (A2: resolution root for relative paths of
        // wingman.vision.findImage; passed in via configJson from jni_bridge)
        std::string filesDir;
    };

    // Constructor/destructor are defined out-of-line (=default/defined in the .cpp):
    // assetDispatcher_ is a unique_ptr<RpcDispatcher> (forward-declared only in this
    // header); an inline default constructor would instantiate member destruction in
    // TUs like jni_bridge.cpp that only see the forward declaration (compile error on
    // sizeof of an incomplete type; confirmed by nightly Android arm64 on 2026-10-18)
    AndroidAgent();
    ~AndroidAgent();

    AndroidAgent(const AndroidAgent&) = delete;
    AndroidAgent& operator=(const AndroidAgent&) = delete;

    // Start (idempotent: returns true if already running)
    bool start(const Config& config);
    // Stop (stops scripts first, then the link; idempotent)
    void stop();

    bool isRunning() const;
    bool isConnected() const;
    bool isScriptRunning() const;

    // Status JSON (consumed by JNI nativeStatus / the Kotlin UI):
    // {"running":bool,"connected":bool,"script":{"running":bool,"executionId":str}}
    std::string statusJson() const;

private:
    runtime::CommandResult onCommand(const std::string& command,
                                     const runtime::CommandData& data);
    void sendScriptOutput(const std::string& scriptId, const std::string& message,
                          const std::string& level);
    std::string nextExecutionId();

    std::unique_ptr<runtime::RemoteClient> client_;
    ScriptRunner runner_;
    Config config_;
    // Device-side persistence for asset.sync (A3): the remote channel goes through
    // RpcDispatcher reusing registerAssetHandlers (wired at start against filesDir/assets)
    std::unique_ptr<rpc::RpcDispatcher> assetDispatcher_;
    mutable std::mutex mutex_;
    // scriptId used for the current script's output relay (set when onCommand starts a
    // script successfully; single-script model)
    std::string activeScriptId_;
    std::uint64_t executionSeq_ = 0;
};

} // namespace wingman::android
