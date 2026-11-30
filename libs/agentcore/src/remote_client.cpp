#include "wingman/agentcore/remote_client.hpp"
#include "wingman/agentcore/event_buffer.hpp"
#include "wingman/agentcore/hmac_sha256.hpp"
#include "platform/host_info.hpp"
#include "proxy_tunnel.hpp"
#include "wingman/transport/transport_client.hpp"
#include <spdlog/spdlog.h>
#include <thread>
#include <chrono>
#include <nlohmann/json.hpp>
#include <random>

namespace wingman::runtime {

// ========== Helpers ==========

namespace {

std::string generateAgentId() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<> dis(1000, 9999);
    return "agent_" + platform::hostname() + "_" + std::to_string(dis(gen));
}

} // anonymous namespace

// ========== RemoteClient implementation ==========

class RemoteClient::Impl {
public:
    RemoteClientConfig config;
    transport::TcpClientPtr client;
    std::thread heartbeatThread;
    std::thread reconnectThread;
    std::atomic<bool> shouldStop{false};
    // Heartbeat thread lifetime mutex: when stop() races with the reconnect thread's
    // connect() -> startHeartbeat(), going lock-free lets "join the old thread / spawn
    // the new one" interleave, and Impl's destructor would then destroy a still
    // joinable thread object, triggering std::terminate.
    std::mutex heartbeatMutex;

    // Time of the last heartbeat
    std::chrono::steady_clock::time_point lastHeartbeat;

    // Agent information
    std::string agentId;
    std::string hostname;
    // Extra agent.register fields (platform/capabilities etc., injected by setRegisterMetadata)
    nlohmann::json registerMetadata = nlohmann::json::object();
    // Registration auth token (injected by setAuthToken; empty = the token field is not sent)
    std::string authToken;
    bool registered = false;

    // Reconnect backoff state
    std::atomic<int> reconnectAttempt{0};

    // ===== Link quality statistics (reported with agent.heartbeat for server/Dashboard monitoring) =====
    // reconnectCount: successful reconnects since process start (the initial connection is not counted)
    std::atomic<int> reconnectCount{0};
    // droppedCount: cumulative drops caused by a full outbox while disconnected
    std::atomic<int> droppedCount{0};
    // Time the current connection was established (steady_clock, feeds sessionUptimeMs)
    std::chrono::steady_clock::time_point connectedAt;
    // Most recent disconnect reason (kept after a successful reconnect for tracing)
    std::mutex reasonMutex;
    std::string lastDisconnectReason;
    bool everConnected = false;

    // Outbound message buffer while disconnected (Notify/event messages only; Responses are not buffered since they go stale)
    static constexpr size_t kMaxOutbox = 100;
    std::mutex outboxMutex;
    std::queue<transport::MessagePtr> outbox;

    // Proxy data plane (Guacamole target forwarding etc.): the raw TCP dialing branch
    // for proxy.* Notify frames. Dial-only, never listens (architectural constraint);
    // connections do not survive a remote link disconnect.
    std::shared_ptr<ProxyTunnel> proxy;
};

RemoteClient::RemoteClient(const RemoteClientConfig& config)
    : impl_(std::make_unique<Impl>()) {
    impl_->config = config;
    impl_->client = transport::createTcpClient();
    impl_->proxy = std::make_shared<ProxyTunnel>(
        [this](const std::string& msgType, const nlohmann::json& fields) -> bool {
            nlohmann::json msg = fields;
            msg["type"] = msgType;
            auto message = std::make_shared<transport::Message>();
            message->header.type = transport::MessageType::Notify;
            message->body = msg.dump();
            // queueable=false: proxy stream data is stale the moment the link drops, and
            // replaying it would corrupt the protocol session; ProxyTunnel uses this to
            // tear down the link, and the server relay cleans up with its session.
            return deliverMessage(message, false);
        });
}

RemoteClient::~RemoteClient() {
    stop();
}

bool RemoteClient::start() {
    if (running_.load()) {
        spdlog::warn("RemoteClient already running");
        return true;
    }

    spdlog::info("Starting RemoteClient - connecting to {}:{}",
        impl_->config.serverIp, impl_->config.serverPort);

    impl_->shouldStop.store(false);

    // Set the message handler (receives the complete message, header included)
    impl_->client->setMessageHandler([this](const transport::MessagePtr& msg) {
        onMessage(msg);
    });

    // Set the event handler
    impl_->client->setEventHandler([this](transport::Session* session, transport::SessionEvent event) {
        switch (event) {
            case transport::SessionEvent::Connected:
                connected_.store(true);
                impl_->lastHeartbeat = std::chrono::steady_clock::now();
                markConnected();
                onEvent(ConnectionState::Connected, "Connected to server");
                break;
            case transport::SessionEvent::Disconnected:
                connected_.store(false);
                impl_->registered = false;
                recordDisconnect("disconnected");
                onEvent(ConnectionState::Disconnected, "Disconnected from server");
                // Reconnection is handled by reconnectLoop polling isConnected(); no direct call needed here
                break;
            case transport::SessionEvent::Error:
                connected_.store(false);
                impl_->registered = false;
                recordDisconnect("connection_error");
                onEvent(ConnectionState::Error, "Connection error");
                break;
            case transport::SessionEvent::Timeout:
                connected_.store(false);
                impl_->registered = false;
                recordDisconnect("connection_timeout");
                onEvent(ConnectionState::Error, "Connection timeout");
                break;
        }
    });

    // Connect to the server
    if (!impl_->client->connect(impl_->config.serverIp, impl_->config.serverPort)) {
        spdlog::warn("Failed to connect to server {}:{}, will retry in background",
            impl_->config.serverIp, impl_->config.serverPort);
        onEvent(ConnectionState::Error, "Failed to connect to server");

        running_.store(true);
        // Start the persistent reconnect loop (exponential backoff)
        startReconnectLoop();
        return false;  // Connection not established; reconnecting in the background
    }

    connected_.store(true);
    impl_->lastHeartbeat = std::chrono::steady_clock::now();
    impl_->reconnectAttempt.store(0);  // Connected; reset the backoff counter
    // markConnected is not called here: TcpClient::connect fires SessionEvent::Connected
    // synchronously before returning, and the event handler above does the accounting.
    // Calling it twice would count the initial connection as a reconnect (reconnects=1),
    // polluting the link stats reported in heartbeats.
    sendRegister();

    // Start the heartbeat
    startHeartbeat();

    // Start the persistent reconnect loop (handles later disconnects)
    startReconnectLoop();

    running_.store(true);
    spdlog::info("RemoteClient started");
    return true;
}

void RemoteClient::stop() {
    // Unconditional teardown (idempotent): running_ is only set at the end of start();
    // if it gated this path, a stop() concurrent with an in-progress start() would miss
    // threads not yet registered and terminate at destruction.
    spdlog::info("Stopping RemoteClient");
    impl_->shouldStop.store(true);
    running_.store(false);
    connected_.store(false);

    // Stop the reconnect thread first: its connect() may be spawning a new heartbeat thread that must exit
    if (impl_->reconnectThread.joinable()) {
        impl_->reconnectThread.join();
    }

    // Then join the heartbeat thread (holding the mutex avoids racing startHeartbeat's spawn)
    {
        std::lock_guard<std::mutex> lock(impl_->heartbeatMutex);
        if (impl_->heartbeatThread.joinable()) {
            impl_->heartbeatThread.join();
        }
    }

    // Disconnect
    if (impl_->client) {
        impl_->client->disconnect();
    }

    // Tear down the proxy data plane: connections do not survive a link disconnect (proxy.data is never queued)
    if (impl_->proxy) {
        impl_->proxy->stop();
    }

    spdlog::info("RemoteClient stopped");
}

void RemoteClient::connect() {
    if (isConnected()) {
        return;
    }

    onEvent(ConnectionState::Connecting, "Connecting to server...");

    if (impl_->client->connect(impl_->config.serverIp, impl_->config.serverPort)) {
        connected_.store(true);
        impl_->lastHeartbeat = std::chrono::steady_clock::now();
        // markConnected is accounted for by the SessionEvent::Connected handler (same as start())

        // Send the agent.register message once connected
        sendRegister();

        // Flush the outbound messages buffered during the disconnect
        flushOutbox();

        startHeartbeat();
    } else {
        onEvent(ConnectionState::Error, "Connection failed");
    }
}

void RemoteClient::disconnect() {
    connected_.store(false);
    impl_->client->disconnect();
}

void RemoteClient::reconnectLoop() {
    spdlog::info("Reconnect loop started (base={}s, cap={}s)",
        impl_->config.reconnectInterval, impl_->config.maxReconnectInterval);
    while (!impl_->shouldStop.load()) {
        if (isConnected()) {
            // Connected: reset the backoff counter and probe again after a short sleep
            impl_->reconnectAttempt.store(0);
            sleepInterruptible(1000);
            continue;
        }

        const int attempt = impl_->reconnectAttempt.fetch_add(1) + 1;
        const int delayMs = computeBackoff(attempt);
        spdlog::warn("Reconnect attempt {} to {}:{} (waiting {:.3f}s)",
            attempt, impl_->config.serverIp, impl_->config.serverPort, delayMs / 1000.0);
        onEvent(ConnectionState::Reconnecting,
            "Reconnecting (attempt " + std::to_string(attempt) + ", backoff "
            + std::to_string(delayMs / 1000) + "." + std::to_string(delayMs % 1000) + "s)");

        if (sleepInterruptible(delayMs)) {
            break;  // Stop signal
        }

        if (!impl_->shouldStop.load()) {
            connect();
        }
    }
    spdlog::info("Reconnect loop ended");
}

// computeBackoff computes the backoff in milliseconds for reconnect attempt N:
// base * 2^(attempt-1), capped at cap, plus 0-999ms of jitter. Milliseconds are returned
// to support sub-second jitter (fix: the old /1000 integer division degenerated jitter
// into a binary 0/1 second value).
int RemoteClient::computeBackoff(int attempt) const {
    const int base = impl_->config.reconnectInterval > 0 ? impl_->config.reconnectInterval : 5;
    int cap = impl_->config.maxReconnectInterval > 0 ? impl_->config.maxReconnectInterval : 60;
    if (cap < base) {
        cap = base;
    }

    int delay = base;
    for (int i = 1; i < attempt && delay < cap; ++i) {
        delay *= 2;
        if (delay >= cap) {
            delay = cap;
            break;
        }
    }
    if (delay > cap) {
        delay = cap;
    }

    // 0-999ms of jitter to avoid a thundering herd of agents reconnecting simultaneously
    std::uniform_int_distribution<> jitter(0, 999);
    std::random_device rd;
    const int jitterMs = jitter(rd);
    return delay * 1000 + jitterMs;  // Return milliseconds
}

// sleepInterruptible sleeps in a way that the stop signal can interrupt (millisecond granularity, polling the stop signal every 100ms); returns true when woken by the stop signal.
bool RemoteClient::sleepInterruptible(int milliseconds) {
    if (milliseconds < 0) {
        milliseconds = 0;
    }
    for (int slept = 0; slept < milliseconds; slept += 100) {
        if (impl_->shouldStop.load()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return false;
}

// startReconnectLoop starts the persistent reconnect loop (only if one is not already running).
void RemoteClient::startReconnectLoop() {
    if (impl_->reconnectThread.joinable()) {
        return;  // A reconnect loop is already running
    }
    impl_->reconnectThread = std::thread([this]() { reconnectLoop(); });
}

void RemoteClient::startHeartbeat() {
    // Heartbeat thread lifetime mutex (see the Impl::heartbeatMutex comment)
    std::lock_guard<std::mutex> lock(impl_->heartbeatMutex);
    // Stop the previous heartbeat thread
    if (impl_->heartbeatThread.joinable()) {
        impl_->heartbeatThread.join();
    }

    // stop() may have run concurrently: do not spawn a new thread, avoiding a leftover joinable thread after its teardown
    if (impl_->shouldStop.load()) {
        return;
    }

    impl_->lastHeartbeat = std::chrono::steady_clock::now();

    // Start a new heartbeat thread
    impl_->heartbeatThread = std::thread([this]() {
        while (!impl_->shouldStop.load() && isConnected()) {
            // Sleep in 100ms slices (same approach as sleepInterruptible): one whole
            // sleep_for(heartbeatInterval) would block the joins in stop()/startHeartbeat()
            // for up to a full heartbeat period (30s by default) — stop would slow process
            // exit, and the join in the reconnect path's startHeartbeat would stretch every
            // reconnect by up to a heartbeat period.
            const int intervalMs = impl_->config.heartbeatInterval * 1000;
            int slept = 0;
            while (!impl_->shouldStop.load() && isConnected() && slept < intervalMs) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                slept += 100;
            }
            if (!impl_->shouldStop.load() && isConnected()) {
                sendHeartbeat();
            }
        }
    });
}

void RemoteClient::sendHeartbeat() {
    // Send the agent.heartbeat JSON message (matches server-side listener.go:342).
    // link carries the link quality stats; the server stores them in its registry so the
    // Dashboard can monitor connection stability.
    nlohmann::json heartbeatMsg = {
        {"type", "agent.heartbeat"},
        {"status", "online"},
        {"resources", nlohmann::json::object()},
        {"link", linkStats()}
    };

    auto message = std::make_shared<transport::Message>();
    message->header.type = transport::MessageType::Notify;
    message->body = heartbeatMsg.dump();

    if (deliverMessage(message, true)) {
        impl_->lastHeartbeat = std::chrono::steady_clock::now();
        spdlog::trace("Agent heartbeat sent");
    } else {
        spdlog::warn("Failed to send agent heartbeat (queued for reconnect)");
        connected_.store(false);
    }
}

void RemoteClient::markConnected() {
    impl_->connectedAt = std::chrono::steady_clock::now();
    // The initial connection is not counted as a reconnect; each later drop-reconnect increments once
    if (impl_->everConnected) {
        impl_->reconnectCount.fetch_add(1);
        spdlog::info("Reconnected (#{})", impl_->reconnectCount.load());
    }
    impl_->everConnected = true;
}

void RemoteClient::recordDisconnect(const std::string& reason) {
    std::lock_guard<std::mutex> lock(impl_->reasonMutex);
    impl_->lastDisconnectReason = reason;
}

nlohmann::json RemoteClient::linkStats() const {
    int64_t uptimeMs = 0;
    if (impl_->connectedAt.time_since_epoch().count() > 0) {
        uptimeMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - impl_->connectedAt).count();
    }
    std::string reason;
    {
        std::lock_guard<std::mutex> lock(impl_->reasonMutex);
        reason = impl_->lastDisconnectReason;
    }
    size_t pending = 0;
    {
        std::lock_guard<std::mutex> lock(impl_->outboxMutex);
        pending = impl_->outbox.size();
    }
    return {
        {"reconnects", impl_->reconnectCount.load()},
        {"dropped", impl_->droppedCount.load()},
        {"outboxPending", static_cast<uint64_t>(pending)},
        {"lastDisconnectReason", reason},
        {"sessionUptimeMs", uptimeMs}
    };
}

void RemoteClient::sendRegister() {
    // Generate or reuse the agent ID
    if (impl_->agentId.empty()) {
        impl_->agentId = generateAgentId();
    }
    if (impl_->hostname.empty()) {
        impl_->hostname = platform::hostname();
    }

    // Send the agent.register JSON message (matches server-side listener.go:340)
    nlohmann::json registerMsg = {
        {"type", "agent.register"},
        {"agentId", impl_->agentId},
        {"hostname", impl_->hostname}
    };
    // Merge the extra registration fields (platform/capabilities etc., see setRegisterMetadata)
    for (auto it = impl_->registerMetadata.begin(); it != impl_->registerMetadata.end(); ++it) {
        registerMsg[it.key()] = it.value();
    }
    // Registration auth (docs/agent-token-auth-design.md §2/§6.1):
    //   challenge mode (useChallengeAuth, explicit A3-P2 opt-in): carries challenge:true
    //   and the plaintext token never crosses the wire; after the server sends a nonce
    //   via auth.challenge, answer with HMAC-SHA256 (handleAuthChallenge).
    //   Plaintext mode (default, P1-compatible): carries a top-level token that the
    //   server compares directly against its allowlist.
    if (impl_->config.useChallengeAuth) {
        if (!impl_->authToken.empty()) {
            registerMsg["challenge"] = true;
        }
    } else if (!impl_->authToken.empty()) {
        registerMsg["token"] = impl_->authToken;
    }

    auto message = std::make_shared<transport::Message>();
    message->header.type = transport::MessageType::Notify;
    message->body = registerMsg.dump();

    if (deliverMessage(message, true)) {
        spdlog::info("Sent agent.register: {} ({})", impl_->agentId, impl_->hostname);
    } else {
        spdlog::warn("Failed to send agent.register (queued for reconnect)");
    }
}

void RemoteClient::handleRegisterAck(const std::string& data) {
    try {
        auto ack = nlohmann::json::parse(data);
        bool success = ack.value("success", false);
        std::string agentId = ack.value("agentId", "");

        if (success && !agentId.empty()) {
            impl_->agentId = agentId;
            impl_->registered = true;
            spdlog::info("Agent registered successfully: {}", agentId);
            onEvent(ConnectionState::Connected, "Agent registered");
        } else {
            spdlog::warn("Agent registration failed");
            onEvent(ConnectionState::Error, "Registration failed");
        }
    } catch (const std::exception& e) {
        spdlog::error("Failed to parse register_ack: {}", e.what());
    }
}

void RemoteClient::sendAgentEvent(const std::string& event, const nlohmann::json& data) {
    // Send an agent.event Notify (matches server-side listener.go:384 case "agent.event").
    // queueable=true: queued to the outbox while disconnected and flushed after
    // reconnecting, so events are not lost.
    sendNotify("agent.event", {
        {"event", event},
        {"data", data},
    });
}

void RemoteClient::sendNotify(const std::string& type, const nlohmann::json& fields) {
    // Generic Notify send: type plus fields merged key by key form the frame body (the
    // counterpart of the server-side sendNotify). queueable=true: queued to the outbox
    // while disconnected and flushed after reconnect.
    nlohmann::json msg = {
        {"type", type},
    };
    for (auto it = fields.begin(); it != fields.end(); ++it) {
        msg[it.key()] = it.value();
    }
    auto message = std::make_shared<transport::Message>();
    message->header.type = transport::MessageType::Notify;
    message->body = msg.dump();
    deliverMessage(message, true);
}

void RemoteClient::onMessage(const transport::MessagePtr& msg) {
    // Handle each message type
    switch (msg->header.type) {
        case transport::MessageType::Notify:
            // Notify messages (register ack, heartbeat response, etc.)
            handleNotifyMessage(msg);
            break;

        case transport::MessageType::Request:
            // Request messages (a command from the server; must be answered with a Response)
            handleRequestMessage(msg);
            break;

        case transport::MessageType::Response:
            // Response messages (we do not send requests proactively yet, so ignore)
            spdlog::trace("Received Response message (seq={})", msg->header.sequence);
            break;

        default:
            spdlog::warn("Unknown message type: {}", static_cast<int>(msg->header.type));
            break;
    }
}

void RemoteClient::handleNotifyMessage(const transport::MessagePtr& msg) {
    try {
        std::string body(msg->body.begin(), msg->body.end());
        auto json = nlohmann::json::parse(body);

        std::string type = json.value("type", "");

        if (type == "agent.register_ack") {
            handleRegisterAck(body);
        } else if (type == "proxy.new" || type == "proxy.data" || type == "proxy.close") {
            // Proxy data plane (Guacamole target forwarding etc.): do not spam info-level logs for each high-frequency frame
            impl_->proxy->handleNotify(type, json);
        } else if (notifyHandler_) {
            // Non-built-in types (inbox.message / team.error / inbox.*_ack ...) go to the host assembly layer for dispatch
            notifyHandler_(type, json);
        } else {
            spdlog::debug("Received Notify: type={}", type);
        }
    } catch (const std::exception& e) {
        spdlog::error("Failed to parse Notify message: {}", e.what());
    }
}

void RemoteClient::handleRequestMessage(const transport::MessagePtr& msg) {
    try {
        std::string body(msg->body.begin(), msg->body.end());
        auto json = nlohmann::json::parse(body);

        std::string method = json.value("method", "");
        std::string type = json.value("type", "");

        // Legacy format compatibility: type is the method
        if (method.empty() && !type.empty()) {
            method = type;
        }

        spdlog::info("Received Request: method={}, seq={}", method, msg->header.sequence);

        // challenge-response registration auth answer (A3-P2 §6.1): the auth credential
        // belongs to the link itself, so it does not go through commandCallback (script
        // command dispatch). key = ASCII bytes of sha256Hex(token), message = ASCII bytes
        // of nonce — matching the server-side tokenMAC byte semantics (hmac_sha256.hpp).
        if (method == "auth.challenge") {
            handleAuthChallenge(msg->header.sequence, json.value("nonce", ""));
            return;
        }

        // Check whether a command callback is bound
        if (!commandCallback_) {
            spdlog::warn("No command callback bound, cannot execute method={}", method);

            // Send a failure response
            auto responseMsg = std::make_shared<transport::Message>();
            responseMsg->header.type = transport::MessageType::Response;
            responseMsg->header.sequence = msg->header.sequence;
            responseMsg->header.reserved = 0;
            responseMsg->body = nlohmann::json{
                {"success", false},
                {"method", method},
                {"error", "command callback not bound"}
            }.dump();
            deliverMessage(responseMsg, false);
            return;
        }

        // Parse the command data
        CommandData cmdData;
        for (auto& [key, value] : json.items()) {
            if (key != "type" && key != "method" && key != "sequence") {
                if (value.is_string()) {
                    cmdData[key] = value.get<std::string>();
                } else if (value.is_number()) {
                    cmdData[key] = value.dump();
                } else {
                    cmdData[key] = value.dump();
                }
            }
        }

        // Run the command callback and get the actual execution result
        CommandResult result = commandCallback_(method, cmdData);

        // Build the response (using the actual success/failure status returned by the callback)
        nlohmann::json response = {
            {"success", result.success},
            {"method", method}
        };

        // Attach error information to the response when present
        if (!result.success && !result.message.empty()) {
            response["error"] = result.message;
        } else if (result.success && !result.message.empty()) {
            response["message"] = result.message;
        }

        if (!result.data.empty()) {
            try {
                response["data"] = nlohmann::json::parse(result.data);
            } catch (const std::exception&) {
                response["data"] = result.data;
            }
        }

        // Send the Response (reusing the same sequence)
        auto responseMsg = std::make_shared<transport::Message>();
        responseMsg->header.type = transport::MessageType::Response;
        responseMsg->header.sequence = msg->header.sequence;  // Keep the same sequence
        responseMsg->header.reserved = 0;
        responseMsg->body = response.dump();

        if (deliverMessage(responseMsg, false)) {
            spdlog::debug("Sent Response for method={}, seq={}", method, msg->header.sequence);
        } else {
            spdlog::warn("Failed to send Response for method={}, seq={}", method, msg->header.sequence);
        }

    } catch (const std::exception& e) {
        spdlog::error("Failed to handle Request message: {}", e.what());

        // Send an error response
        auto responseMsg = std::make_shared<transport::Message>();
        responseMsg->header.type = transport::MessageType::Response;
        responseMsg->header.sequence = msg->header.sequence;
        responseMsg->header.reserved = 0;
        responseMsg->body = nlohmann::json{
            {"success", false},
            {"error", e.what()}
        }.dump();

        deliverMessage(responseMsg, false);
    }
}

// auth.challenge answer (A3-P2 §6.1): replies with a Response (same sequence) carrying
// {"hmac": hex}, where mac = HMAC-SHA256(key, nonce) and key = the ASCII bytes of
// sha256Hex(token) — server-side env sources derive the same value from the plaintext
// and DB sources verify against the hash column directly, so the token plaintext never
// crosses the wire. With no token, an empty hmac is returned and the server's failed
// verification follows the unified rejection path (register_ack success:false + disconnect).
void RemoteClient::handleAuthChallenge(std::uint32_t sequence, const std::string& nonce) {
    nlohmann::json response;
    if (impl_->authToken.empty()) {
        response = {{"hmac", ""}, {"error", "no auth token configured"}};
        spdlog::warn("Received auth.challenge but no auth token configured");
    } else {
        response = {{"hmac", hmacSha256HexKey(sha256Hex(impl_->authToken), nonce)}};
        spdlog::info("Answered auth.challenge (seq={})", sequence);
    }

    auto responseMsg = std::make_shared<transport::Message>();
    responseMsg->header.type = transport::MessageType::Response;
    responseMsg->header.sequence = sequence;
    responseMsg->header.reserved = 0;
    responseMsg->body = response.dump();

    if (!deliverMessage(responseMsg, false)) {
        spdlog::warn("Failed to send auth.challenge response (seq={})", sequence);
    }
}

void RemoteClient::onEvent(ConnectionState state, const std::string& message) {
    state_.store(static_cast<int>(state), std::memory_order_relaxed);
    spdlog::info("RemoteClient event: {} - {}", stateName(state), message);

    // Push into the EventBuffer; the GUI pulls it via events.drain and updates the remote connection indicator.
    nlohmann::json payload = {
        {"state", stateName(state)},
        {"message", message},
    };
    EventBuffer::instance().push("connection.state_changed", std::move(payload));

    if (eventCallback_) {
        ConnectionEvent event;
        event.state = state;
        event.message = message;
        eventCallback_(event);
    }
}

std::string RemoteClient::stateName(ConnectionState state) {
    switch (state) {
        case ConnectionState::Connected: return "connected";
        case ConnectionState::Connecting: return "connecting";
        case ConnectionState::Reconnecting: return "reconnecting";
        case ConnectionState::Disconnected: return "disconnected";
        case ConnectionState::Error: return "error";
    }
    return "disconnected";
}

const RemoteClientConfig& RemoteClient::getConfig() const {
    return impl_->config;
}

void RemoteClient::setIdentity(const std::string& agentId, const std::string& hostname) {
    impl_->agentId = agentId;
    impl_->hostname = hostname;
}

void RemoteClient::setRegisterMetadata(const nlohmann::json& fields) {
    impl_->registerMetadata = fields;
}

void RemoteClient::setAuthToken(const std::string& token) {
    impl_->authToken = token;
}

// deliverMessage delivers an outbound message: sent immediately while connected; on
// failure it is queued to the disconnect buffer when queueable. Response/Error messages
// (queueable=false) are never buffered — they are stale after a reconnect, so they are
// dropped directly.
bool RemoteClient::deliverMessage(const transport::MessagePtr& msg, bool queueable) {
    if (isConnected() && impl_->client && impl_->client->send(msg)) {
        return true;
    }
    if (queueable) {
        std::lock_guard<std::mutex> lock(impl_->outboxMutex);
        if (impl_->outbox.size() < impl_->kMaxOutbox) {
            impl_->outbox.push(msg);
        } else {
            impl_->droppedCount.fetch_add(1);
            spdlog::warn("Outbox full ({}), dropping outbound message (total dropped: {})",
                impl_->kMaxOutbox, impl_->droppedCount.load());
        }
    }
    return false;
}

// flushOutbox flushes the buffered Notify/event messages after a successful reconnect.
void RemoteClient::flushOutbox() {
    std::queue<transport::MessagePtr> drained;
    {
        std::lock_guard<std::mutex> lock(impl_->outboxMutex);
        drained.swap(impl_->outbox);
    }
    if (drained.empty()) {
        return;
    }
    spdlog::info("Flushing {} buffered outbound message(s)", drained.size());
    while (!drained.empty()) {
        if (impl_->client) {
            impl_->client->send(drained.front());
        }
        drained.pop();
    }
}

} // namespace wingman::runtime
