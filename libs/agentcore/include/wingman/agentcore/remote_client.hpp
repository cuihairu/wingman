#pragma once

#include "wingman/agentcore/remote_client_config.hpp"

// Moved down from apps/agent (2026-09-22): the desktop runtime and the Android agent
// link this same source. The namespace stays wingman::runtime (matching docs/callers).
#include "wingman/transport/transport.hpp"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <functional>
#include <mutex>
#include <queue>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>
#include <map>

namespace wingman::runtime {

// ========== Command Callback ==========
// Handles commands delivered by the server (e.g. system.shutdown, run_script)

using CommandData = std::map<std::string, std::string>;

/**
 * @brief Command execution result
 * Returns actual success/failure status to the server
 */
struct CommandResult {
    bool success = false;
    std::string message;  // Error message if success=false, or additional info
    std::string data;     // Optional JSON object/array payload

    static CommandResult ok(const std::string& msg = "") {
        return {true, msg, ""};
    }

    static CommandResult okData(const std::string& jsonData, const std::string& msg = "") {
        return {true, msg, jsonData};
    }

    static CommandResult error(const std::string& msg) {
        return {false, msg, ""};
    }
};

using CommandCallback = std::function<CommandResult(const std::string& command, const CommandData& data)>;

// ========== Notify downstream handler ==========
// Of the Notify frames the server pushes, everything except the types RemoteClient
// handles internally (agent.register_ack, proxy.*, and auth.challenge) — i.e.
// inbox.message, team.error, inbox.*_ack, and future types — is handed to the host
// assembly layer through this handler for dispatch. The handler runs on the message
// thread and must not reenter RemoteClient's locking methods.
using NotifyHandler = std::function<void(const std::string& type, const nlohmann::json& body)>;

// ========== Connection State ==========

enum class ConnectionState {
    Disconnected,
    Connecting,
    Connected,
    Reconnecting,
    Error
};

// ========== Connection events ==========

struct ConnectionEvent {
    ConnectionState state;
    std::string message;
};

using ConnectionCallback = std::function<void(const ConnectionEvent&)>;

// ========== Active mode ==========

class RemoteClient {
    class Impl;

public:
    RemoteClient(const RemoteClientConfig& config);
    ~RemoteClient();

    // Start/stop
    bool start();
    void stop();
    bool isRunning() const { return running_.load(); }
    bool isConnected() const { return connected_.load(); }

    // Event callback
    void setEventCallback(ConnectionCallback callback) {
        eventCallback_ = std::move(callback);
    }

    // Command callback (handles commands delivered by the server)
    void setCommandCallback(CommandCallback callback) {
        commandCallback_ = std::move(callback);
    }

    // Get the configuration
    const RemoteClientConfig& getConfig() const;

    // Set the registration identity (must be called before start()). Empty fields keep
// the default behavior: agentId is generated as agent_<hostname>_<rand> and hostname
// comes from the system hostname. On Android the device identity is passed from the
// Kotlin side over JNI (docs/android-agent-design.md §3.3).
    void setIdentity(const std::string& agentId, const std::string& hostname);

    // Set extra agent.register fields (must be called before start()); merged key by key
// into the top level of the register message. Android passes
// {"platform": "android", "capabilities": {...}}; the desktop side leaves it unset and
// the server normalizes that to desktop.
    void setRegisterMetadata(const nlohmann::json& fields);

    // Set the registration auth token (must be called before start()): written to the
// top-level "token" field of the register payload; when empty the field is not sent
// (no need to set it while server auth is disabled).
// See docs/agent-token-auth-design.md §2.1/§4.1.
    void setAuthToken(const std::string& token);

    // Current connection state name
// (connected/connecting/reconnecting/disconnected/error). The local RPC
// system.getStatus exposes the remote link state to the GUI through this, fixing the
// staleness of the event-driven approach.
    std::string connectionStateName() const {
        return stateName(static_cast<ConnectionState>(state_.load(std::memory_order_relaxed)));
    }

    // stateName maps a ConnectionState to the string name used in remote events.
    static std::string stateName(ConnectionState state);

    // Event forwarding: pushes runtime events (trigger_fired / script_state, etc.) to the
// Go server as an agent.event Notify. Counterpart on the server is listener.go
// handleNotify -> case "agent.event" -> handleEvent (broadcast to the Dashboard WS).
    void sendAgentEvent(const std::string& event, const nlohmann::json& data);

    // Generic Notify send (the counterpart of the server-side sendNotify): type plus
// fields merged key by key form the frame body. queueable=true: queued to the outbox
// while disconnected and flushed after reconnect. The team collaboration bridge
// (apps/agent) forwards team.outbound events of the wingman.team.* scripts through
// this (team.join / team.leave / team.vote_* / team.status_report / team.broadcast).
    void sendNotify(const std::string& type, const nlohmann::json& fields);

    // Notify downstream dispatch callback (frames other than the built-in types go to the host through this; see the NotifyHandler comment)
    void setNotifyHandler(NotifyHandler callback) {
        notifyHandler_ = std::move(callback);
    }

private:
    // Connection management
    void connect();
    void disconnect();
    void reconnectLoop();           // Persistent reconnect loop (exponential backoff)
    int computeBackoff(int attempt) const;          // Backoff in milliseconds (with 0-999ms jitter, capped)
    bool sleepInterruptible(int milliseconds);      // Sleep interruptible by the stop signal (100ms polling granularity)
    void startReconnectLoop();              // Start the persistent reconnect loop

    // Outbound message delivery (with a disconnect buffer)
    bool deliverMessage(const transport::MessagePtr& msg, bool queueable);
    void flushOutbox();                     // Flush the buffered queue after a successful reconnect

    // Heartbeat
    void startHeartbeat();
    void sendHeartbeat();

    // Link quality statistics (reported inside agent.heartbeat)
    void markConnected();                    // Connection established: refresh connectedAt; count reconnects after the first
    void recordDisconnect(const std::string& reason);  // Record the most recent disconnect reason
    nlohmann::json linkStats() const;        // Assemble the link stats JSON (thread-safe snapshot)

    // Registration
    void sendRegister();
    void handleRegisterAck(const std::string& data);

    // Message handling
    void onMessage(const transport::MessagePtr& msg);  // Receive a complete message (header included)
    void handleNotifyMessage(const transport::MessagePtr& msg);  // Handle a Notify message
    void handleRequestMessage(const transport::MessagePtr& msg);  // Handle a Request message and reply with a Response
    void handleAuthChallenge(std::uint32_t sequence, const std::string& nonce);  // A3-P2 §6.1: answer auth.challenge (HMAC-SHA256)
    void onEvent(ConnectionState state, const std::string& message);

    // P-Impl
    std::unique_ptr<Impl> impl_;

    // Runtime state
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    // Current ConnectionState (stored as int, for local state queries)
    std::atomic<int> state_{static_cast<int>(ConnectionState::Disconnected)};

    ConnectionCallback eventCallback_;
    CommandCallback commandCallback_;
    NotifyHandler notifyHandler_;
};

} // namespace wingman::runtime
