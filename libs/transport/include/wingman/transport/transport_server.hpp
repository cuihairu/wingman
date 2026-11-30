#pragma once

#include "wingman/transport/transport.hpp"
#include "wingman/transport/session/session.hpp"
#include "wingman/transport/channel/channel.hpp"
#include <asio.hpp>
#include <atomic>
#include <map>
#include <mutex>
#include <optional>

namespace wingman::transport {

// ========== Transport Server implementation ==========

class TcpServer : public TransportServer {
public:
    TcpServer()
        : ioContext_(),
          acceptor_(ioContext_),
          nextSessionId_(1) {}

    ~TcpServer() override {
        stop();
    }

    // Start
    bool start() override {
        if (running_) return true;
        // Recreate the work guard (released in the previous stop()): without it,
        // ioContext_.run() returns immediately with no async work and the IO thread
        // exits, while async_accept is registered only in the later listen() — in
        // the start→listen order the server would never accept connections
        workGuard_.emplace(asio::make_work_guard(ioContext_));
        running_ = true;

        // Start the IO thread
        ioThread_ = std::thread([this]() {
            ioContext_.run();
        });

        return true;
    }

    // Stop
    void stop() override {
        if (!running_) return;
        running_ = false;

        // Close all sessions
        closeAllSessions();

        // Stop accepting connections (cancel pending async_accept)
        asio::error_code ec;
        acceptor_.close(ec);

        // Release the work guard; the IO thread drains cancelled callbacks and
        // exits naturally when no work remains (do not call ioContext_.stop(), to
        // avoid leftover handlers running after restart)
        workGuard_.reset();

        if (ioThread_.joinable()) {
            ioThread_.join();
        }

        // Reset the IO context for any later start()
        ioContext_.restart();
    }

    // Listen
    bool listen(const std::string& host, int port) override {
        try {
            asio::ip::tcp::endpoint endpoint(asio::ip::make_address(host), static_cast<asio::ip::port_type>(port));
            acceptor_.open(endpoint.protocol());
            acceptor_.set_option(asio::socket_base::reuse_address(true));
            acceptor_.bind(endpoint);
            acceptor_.listen();

            // Start accepting connections
            acceptNext();

            return true;
        } catch (const std::exception&) {
            return false;
        }
    }

    // Session management
    size_t getSessionCount() const override {
        std::lock_guard lock(sessionsMutex_);
        return sessions_.size();
    }

    std::vector<SessionId> getSessionIds() const override {
        std::lock_guard lock(sessionsMutex_);
        std::vector<SessionId> ids;
        for (const auto& [id, _] : sessions_) {
            ids.push_back(id);
        }
        return ids;
    }

    Session* getSession(SessionId id) override {
        std::lock_guard lock(sessionsMutex_);
        auto it = sessions_.find(id);
        return it != sessions_.end() ? it->second.get() : nullptr;
    }

    void closeSession(SessionId id) override {
        std::lock_guard lock(sessionsMutex_);
        auto it = sessions_.find(id);
        if (it != sessions_.end()) {
            it->second->close();
            channelManager_.removeBySession(id);
            sessions_.erase(it);
        }
    }

    void closeAllSessions() {
        std::lock_guard lock(sessionsMutex_);
        for (auto& [id, session] : sessions_) {
            session->close();
        }
        sessions_.clear();
        channelManager_.closeAll();
    }

    // Send a message
    bool send(SessionId sessionId, const MessagePtr& message) override {
        std::lock_guard lock(sessionsMutex_);
        auto it = sessions_.find(sessionId);
        if (it == sessions_.end()) {
            return false;
        }
        return it->second->send(message);
    }

    // Broadcast a message
    void broadcast(const MessagePtr& message) override {
        std::lock_guard lock(sessionsMutex_);
        for (auto& [id, session] : sessions_) {
            session->send(message);
        }
    }

    bool isRunning() const override {
        return running_;
    }

private:
    void acceptNext() {
        acceptor_.async_accept([this](asio::error_code ec, asio::ip::tcp::socket socket) {
            if (!running_) return;

            if (!ec) {
                // Create a new session
                auto sessionId = nextSessionId_++;
                auto session = TcpSession::create(sessionId, std::move(socket));

                // Capture only a raw pointer in the callback: the callback itself is stored
                // in the session, so capturing a shared_ptr would create a reference cycle
                // and leak the session forever. Lifetime is safe because the callback is
                // always invoked inside an async handler holding shared_from_this().
                Session* sessionPtr = session.get();

                // Set callbacks
                session->setMessageCallback([this, sessionPtr](const MessagePtr& msg) {
                    handleMessage(sessionPtr, msg);
                });

                session->setEventCallback([this, sessionPtr](SessionEvent event, const std::string& /*info*/) {
                    handleEvent(sessionPtr, event);
                    // A peer disconnect shows up as an async_read EOF -> Session emits an
                    // Error event; both Error and Disconnected must clean up the session, or it leaks in the map
                    if (event == SessionEvent::Disconnected || event == SessionEvent::Error) {
                        closeSession(sessionPtr->getId());
                    }
                });

                // Start receiving
                session->startReceive();

                // Add to the session list
                {
                    std::lock_guard lock(sessionsMutex_);
                    sessions_[sessionId] = session;
                }

                // Fire the connected event
                handleEvent(session.get(), SessionEvent::Connected);
            }

            // Keep accepting
            acceptNext();
        });
    }

    asio::io_context ioContext_;
    asio::ip::tcp::acceptor acceptor_;
    // Work guard (created in start(), released in stop()): prevents ioContext_.run()
    // from returning immediately when there is no async work — async_accept is
    // registered in listen(), after start(). This asio version's guard is not assignable, so it is held in optional
    std::optional<asio::executor_work_guard<asio::io_context::executor_type>> workGuard_;
    std::thread ioThread_;
    std::atomic<bool> running_ = false;
    SessionId nextSessionId_;

    mutable std::mutex sessionsMutex_;
    std::map<SessionId, SessionPtr> sessions_;

    ChannelManager channelManager_;
};

} // namespace wingman::transport
