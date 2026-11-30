#pragma once
// wingman::agentcore unit tests
//
// Covers two core blocks that previously had 0% line coverage:
//   - EventBuffer   local UI event buffer (capacity eviction / sink forwarding / drain pull model)
//   - RemoteClient  outbound remote link (registration / heartbeat / command dispatch / disconnect outbox / reconnect)
//
// RemoteClient connects and exchanges data for real over a loopback TcpServer
// (same TransportEnv pattern as libs/transport); every wait is bounded, the
// whole suite has no external dependencies and runs headless.

#include <gtest/gtest.h>

#include "proxy_tunnel.hpp"
#include "wingman/agentcore/event_buffer.hpp"
#include "wingman/agentcore/hmac_sha256.hpp"
#include "wingman/agentcore/remote_client.hpp"
#include "wingman/agentcore/remote_client_config.hpp"
#include "wingman/transport/transport.hpp"

#include <nlohmann/json.hpp>
#include <asio.hpp>

#include <atomic>
#include <condition_variable>
#include <chrono>
#include <optional>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace wingman::runtime;
using namespace wingman::transport;
using namespace std::chrono_literals;


// inline lowercase hex in the test (independent reference implementation,
// used to cross-check hmac_sha256 vector agreement)
inline std::string testHexEncode(const std::string& in) {
    static const char* tab = "0123456789abcdef";
    std::string out;
    out.reserve(in.size() * 2);
    for (unsigned char c : in) {
        out += tab[c >> 4];
        out += tab[c & 0x0f];
    }
    return out;
}

// pick a free port (probe by binding then releasing)
inline int findFreePort() {
    asio::io_context io;
    asio::ip::tcp::acceptor acceptor(io);
    asio::ip::tcp::endpoint endpoint(asio::ip::make_address("127.0.0.1"), 0);
    acceptor.open(endpoint.protocol());
    acceptor.bind(endpoint);
    auto port = acceptor.local_endpoint().port();
    acceptor.close();
    return static_cast<int>(port);
}

class RemoteClientTest : public ::testing::Test {
protected:
    void SetUp() override {
        port_ = findFreePort();
        server_ = createTcpServer();
        server_->setMessageHandler([this](const MessagePtr& msg) {
            std::lock_guard<std::mutex> lock(mutex_);
            serverMessages_.push_back(msg);
            cv_.notify_all();
        });
        EventBuffer::instance().setRemoteSink(nullptr);
        EventBuffer::instance().clear();
    }

    void TearDown() override {
        client_.reset();
        server_->stop();
        EventBuffer::instance().setRemoteSink(nullptr);
        EventBuffer::instance().clear();
    }

    RemoteClientConfig makeConfig(int heartbeatSeconds = 30) {
        RemoteClientConfig config;
        config.serverIp = "127.0.0.1";
        config.serverPort = port_;
        config.heartbeatInterval = heartbeatSeconds;
        config.reconnectInterval = 1;
        config.maxReconnectInterval = 1;
        return config;
    }

    bool startServer() {
        if (!server_->listen("127.0.0.1", port_)) return false;
        return server_->start();
    }

    bool waitServerMessages(std::size_t n, std::chrono::milliseconds timeout = 3000ms) {
        std::unique_lock<std::mutex> lock(mutex_);
        return cv_.wait_for(lock, timeout, [&] { return serverMessages_.size() >= n; });
    }

    // start server and client, wait for agent.register to arrive and reply with a registration ack (optional failure ack).
    bool connectAndRegister(bool ackSuccess = true, const std::string& ackId = "srv-42") {
        if (!startServer()) return false;
        client_ = std::make_unique<RemoteClient>(makeConfig());
        if (!client_->start()) return false;
        if (!waitServerMessages(1)) return false;
        nlohmann::json ack = {
            {"type", "agent.register_ack"},
            {"success", ackSuccess},
            {"agentId", ackId},
        };
        auto msg = Message::create(MessageType::Notify, ack.dump());
        return server_->send(server_->getSessionIds()[0], msg);
    }

    bool waitClientState(RemoteClient& client, const std::string& stateName,
                         std::chrono::milliseconds timeout = 3000ms) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            if (client.connectionStateName() == stateName) return true;
            std::this_thread::sleep_for(10ms);
        }
        return client.connectionStateName() == stateName;
    }

    int port_ = 0;
    TcpServerPtr server_;
    std::unique_ptr<RemoteClient> client_;

    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<MessagePtr> serverMessages_;
};

