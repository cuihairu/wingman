#pragma once

// ========== wingman-transport ==========
// Layered transport architecture
//
// Architecture layers:
// 1. Session layer - manages a single connection session
// 2. Channel layer - message channels (multiplexing)
// 3. Transport layer - transport abstraction (TCP/WebSocket)
// 4. Handler layer - message handling

#include "wingman/transport/session/session.hpp"
#include "wingman/transport/session/tcp_session.hpp"
#include "wingman/transport/channel/channel.hpp"
#include <memory>

namespace wingman::transport {

// ========== Transport types ==========

enum class TransportType {
    TCP,
    WebSocket
};

// ========== Forward declarations ==========

class TransportServer;
class TransportClient;

// ========== Message definitions ==========

using MessageHandler = std::function<void(const MessagePtr&)>;
using EventHandler = std::function<void(Session*, SessionEvent)>;

// ========== Transport layer ==========

class Transport {
public:
    virtual ~Transport() = default;

    // Start/stop
    virtual bool start() = 0;
    virtual void stop() = 0;
    virtual bool isRunning() const = 0;

    // Session management
    virtual size_t getSessionCount() const = 0;
    virtual std::vector<SessionId> getSessionIds() const = 0;
    virtual Session* getSession(SessionId id) = 0;
    virtual void closeSession(SessionId id) = 0;

    // Broadcast a message
    virtual void broadcast(const MessagePtr& message) = 0;

    // Callback setters
    void setMessageHandler(MessageHandler handler) { messageHandler_ = std::move(handler); }
    void setEventHandler(EventHandler handler) { eventHandler_ = std::move(handler); }

protected:
    MessageHandler messageHandler_;
    EventHandler eventHandler_;

    void handleMessage(Session* /*session*/, const MessagePtr& message) {
        if (messageHandler_) {
            messageHandler_(message);
        }
    }

    void handleEvent(Session* session, SessionEvent event) {
        if (eventHandler_) {
            eventHandler_(session, event);
        }
    }
};

// ========== Client transport ==========

class TransportClient : public Transport {
public:
    static std::unique_ptr<TransportClient> create(TransportType type);

    using Transport::getSession;

    // Connect
    virtual bool connect(const std::string& host, int port) = 0;
    virtual void disconnect() = 0;
    virtual bool isConnected() const = 0;

    // Send a message
    virtual bool send(const MessagePtr& message) = 0;

    // Get the current session
    virtual Session* getSession() = 0;
};

// ========== Server transport ==========

class TransportServer : public Transport {
public:
    static std::unique_ptr<TransportServer> create(TransportType type);

    // Listen
    virtual bool listen(const std::string& host, int port) = 0;

    // Send a message to a specific session
    virtual bool send(SessionId sessionId, const MessagePtr& message) = 0;
};

// ========== Convenience types ==========

using TcpServerPtr = std::unique_ptr<TransportServer>;
using TcpClientPtr = std::unique_ptr<TransportClient>;

// Factory functions
inline TcpServerPtr createTcpServer() {
    return TransportServer::create(TransportType::TCP);
}

inline TcpClientPtr createTcpClient() {
    return TransportClient::create(TransportType::TCP);
}

} // namespace wingman::transport
