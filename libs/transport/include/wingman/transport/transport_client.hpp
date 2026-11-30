#pragma once

#include "wingman/transport/transport.hpp"
#include "wingman/transport/session/session.hpp"
#include "wingman/transport/session/tcp_session.hpp"
#include "wingman/transport/channel/channel.hpp"
#include <asio.hpp>
#include <atomic>
#include <future>

namespace wingman::transport {

// ========== Transport Client implementation ==========

class TcpClient : public TransportClient {
public:
    TcpClient()
        : ioContext_(),
          socket_(ioContext_),
          session_(nullptr),
          connected_(false) {}

    ~TcpClient() override {
        disconnect();
    }

    // Connect
    bool connect(const std::string& host, int port) override {
        try {
            // Reconnect entry point (RemoteClient's reconnectLoop calls connect directly,
            // bypassing disconnect): the old IO thread is still joinable, so assigning
            // it a new thread would call std::terminate; the old socket was moved into the
            // session and asio reopens it after reset. Implicitly close the previous connection first.
            if (ioThread_.joinable() || session_) {
                disconnect();
            }
            asio::ip::tcp::endpoint endpoint(asio::ip::make_address(host), static_cast<asio::ip::port_type>(port));
            asio::error_code ec;

            // Synchronous connect
            socket_.connect(endpoint, ec);
            if (ec) {
                if (eventHandler_) {
                    eventHandler_(nullptr, SessionEvent::Error);
                }
                return false;
            }

            // Create the session
            session_ = TcpSession::create(0, std::move(socket_));

            // Set callbacks
            session_->setMessageCallback([this](const MessagePtr& msg) {
                handleMessage(session_.get(), msg);
            });

            session_->setEventCallback([this](SessionEvent event, const std::string& /*info*/) {
                // A server disconnect shows up as an async_read EOF -> Session emits an
                // Error event; clear the flag too, or isConnected()/getSessionCount() becomes stale
                if (event == SessionEvent::Disconnected || event == SessionEvent::Error) {
                    connected_ = false;
                }
                if (eventHandler_) {
                    eventHandler_(session_.get(), event);
                }
            });

            // Start receiving
            session_->startReceive();

            // Start the IO thread
            ioThread_ = std::thread([this]() {
                ioContext_.run();
            });

            connected_ = true;

            // Fire the connected event
            if (eventHandler_) {
                eventHandler_(session_.get(), SessionEvent::Connected);
            }

            return true;
        } catch (const std::exception&) {
            return false;
        }
    }

    // Disconnect
    void disconnect() override {
        connected_ = false;

        if (session_) {
            // Cancel pending async operations (close already serializes concurrent calls).
            // Do not call stop() first: let the IO thread drain cancelled callbacks and exit
            // naturally when no work remains; otherwise aborted handlers would linger in the
            // restarted io_context and run in the next connect()'s run(), corrupting state.
            session_->close();
        }

        if (ioThread_.joinable()) {
            ioThread_.join();
        }

        // After join, the IO thread has exited, so reset has no concurrent readers
        session_.reset();

        // Reset the IO context for the next connect
        ioContext_.restart();
        socket_ = asio::ip::tcp::socket(ioContext_);
    }

    // Send a message
    bool send(const MessagePtr& message) override {
        if (!session_ || !connected_) {
            return false;
        }
        return session_->send(message);
    }

    // Request-response mode
    std::future<MessagePtr> request(const MessagePtr& request) {
        auto promise = std::make_shared<std::promise<MessagePtr>>();

        if (!session_ || !connected_) {
            promise->set_value(nullptr);
            return promise->get_future();
        }

        // Set the sequence number
        request->header.sequence = nextSequence_++;
        request->header.type = MessageType::Request;

        // Save the promise
        {
            std::lock_guard lock(pendingMutex_);
            pendingRequests_[request->header.sequence] = promise;
        }

        // Send
        session_->send(request);

        return promise->get_future();
    }

    // Check whether connected
    bool isConnected() const override {
        return connected_ && session_ && session_->isConnected();
    }

    // Start/stop (a client needs no explicit start)
    bool start() override { return true; }
    void stop() override { disconnect(); }
    bool isRunning() const override { return isConnected(); }

    // Session management (a client has only one session)
    size_t getSessionCount() const override {
        return connected_ ? 1 : 0;
    }

    std::vector<SessionId> getSessionIds() const override {
        if (connected_) {
            return {0};
        }
        return {};
    }

    Session* getSession(SessionId /*id*/) override {
        return session_.get();
    }

    Session* getSession() override {
        return session_.get();
    }

    void closeSession(SessionId /*id*/) override {
        disconnect();
    }

    void broadcast(const MessagePtr& message) override {
        send(message);
    }

private:
    void handleMessage(Session* /*session*/, const MessagePtr& message) {
        // Check whether this is a response
        if (message->header.type == MessageType::Response) {
            std::lock_guard lock(pendingMutex_);
            auto it = pendingRequests_.find(message->header.sequence);
            if (it != pendingRequests_.end()) {
                it->second->set_value(message);
                pendingRequests_.erase(it);
                return;
            }
        }

        // Pass other messages to the handler
        Transport::handleMessage(session_ ? session_.get() : nullptr, message);
    }

    asio::io_context ioContext_;
    asio::ip::tcp::socket socket_;
    std::thread ioThread_;
    SessionPtr session_;
    std::atomic<bool> connected_;

    uint32_t nextSequence_ = 1;
    std::mutex pendingMutex_;
    std::map<uint32_t, std::shared_ptr<std::promise<MessagePtr>>> pendingRequests_;
};

} // namespace wingman::transport
