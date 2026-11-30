// Unix domain socket channel tests: depend on POSIX socket APIs (sys/un.h, ::getpid, etc.),
// compiled only on non-Windows platforms. CMake likewise excludes them with NOT WIN32; this guard is a double check.
#if !defined(_WIN32)

#include <gtest/gtest.h>
#include "platform/posix/unix_socket_channel.hpp"
#include "fd_exhaustion.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
using namespace wingman::ipc;

namespace {

std::string makeSocketPath() {
    static std::atomic<uint64_t> counter{0};
    const char* tmpdir = std::getenv("TMPDIR");
    std::string base = (tmpdir && *tmpdir) ? tmpdir : "/tmp";
    return base + "/wingman_unix_test_" + std::to_string(::getpid()) + "_"
         + std::to_string(++counter) + ".sock";
}

class MessageCollector {
public:
    void record(const IpcMessage& msg) {
        std::lock_guard<std::mutex> lock(mutex_);
        messages.push_back(msg);
        cv_.notify_all();
    }

    bool waitFor(size_t expected, std::chrono::milliseconds timeout = 2s) {
        std::unique_lock<std::mutex> lock(mutex_);
        return cv_.wait_for(lock, timeout, [&] { return messages.size() >= expected; });
    }

    size_t size() {
        std::lock_guard<std::mutex> lock(mutex_);
        return messages.size();
    }

    IpcMessage at(size_t idx) {
        std::lock_guard<std::mutex> lock(mutex_);
        return messages.at(idx);
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        messages.clear();
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<IpcMessage> messages;
};

} // namespace

// ========== construction and state ==========

TEST(UnixSocketChannelTest, ConstructServerMode) {
    UnixSocketChannel channel(true, "/tmp/test_server.sock");
    EXPECT_FALSE(channel.isConnected());
    EXPECT_EQ(channel.getState(), IpcState::Disconnected);
    EXPECT_EQ(channel.getTransport(), IpcTransport::UnixSocket);
    EXPECT_EQ(channel.getBackendName(), "UnixSocket");
    EXPECT_EQ(channel.getEndpoint(), "/tmp/test_server.sock");
}

TEST(UnixSocketChannelTest, ConstructClientMode) {
    UnixSocketChannel channel(false, "/tmp/test_client.sock");
    EXPECT_FALSE(channel.isConnected());
    EXPECT_EQ(channel.getBackendName(), "UnixSocket");
}

TEST(UnixSocketChannelTest, DisconnectWhenDisconnectedIsNoOp) {
    UnixSocketChannel channel(false, "/tmp/nowhere.sock");
    EXPECT_NO_THROW(channel.disconnect());
    EXPECT_EQ(channel.getState(), IpcState::Disconnected);
}

TEST(UnixSocketChannelTest, SendWhenDisconnectedReturnsFalse) {
    UnixSocketChannel channel(false, "/tmp/nowhere.sock");
    IpcMessage msg;
    msg.type = IpcMessageType::Request;
    msg.method = "test";
    EXPECT_FALSE(channel.send(msg));
    EXPECT_EQ(channel.sendRequest("method", "{}"), 0u);
    EXPECT_FALSE(channel.sendEvent("event", "{}"));
}

TEST(UnixSocketChannelTest, ClientConnectToMissingSocketFails) {
    UnixSocketChannel channel(false, "/tmp/wingman_missing_" + std::to_string(::getpid()) + ".sock");
    EXPECT_FALSE(channel.connect(""));
    EXPECT_EQ(channel.getState(), IpcState::Error);
}

TEST(UnixSocketChannelTest, ClientConnectOverridesEndpoint) {
    std::string path = makeSocketPath();
    UnixSocketChannel server(true, path);
    ASSERT_TRUE(server.connect(""));

    UnixSocketChannel client(false, "/tmp/somewhere_else.sock");
    // Override the path via the endpoint parameter
    EXPECT_TRUE(client.connect(path));
    EXPECT_EQ(client.getEndpoint(), path);

    client.disconnect();
    server.disconnect();
}

TEST(UnixSocketChannelTest, ServerBindFailureSetsError) {
    // Bind to a path in a nonexistent directory -> bind fails
    UnixSocketChannel server(true, "/tmp/wingman_no_such_dir_12345/x.sock");
    EXPECT_FALSE(server.connect(""));
    EXPECT_EQ(server.getState(), IpcState::Error);
}

TEST(UnixSocketChannelTest, ServerConnectWhenAlreadyConnectedReturnsTrue) {
    std::string path = makeSocketPath();
    UnixSocketChannel server(true, path);
    ASSERT_TRUE(server.connect(""));
    // Reconnecting while connected simply returns true
    EXPECT_TRUE(server.connect(""));
    server.disconnect();
}

// ========== bidirectional communication ==========

class UnixSocketChannelTestEnv : public ::testing::Test {
protected:
    void SetUp() override {
        path = makeSocketPath();
        server = std::make_unique<UnixSocketChannel>(true, path);
        client = std::make_unique<UnixSocketChannel>(false, path);

        serverCollector = std::make_unique<MessageCollector>();
        clientCollector = std::make_unique<MessageCollector>();

        server->setMessageCallback([this](const IpcMessage& msg) {
            serverCollector->record(msg);
        });
        client->setMessageCallback([this](const IpcMessage& msg) {
            clientCollector->record(msg);
        });
    }

    void TearDown() override {
        if (client) client->disconnect();
        if (server) server->disconnect();
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }

    bool connectPair() {
        std::atomic<bool> serverOk{false};
        std::thread serverThread([&] {
            serverOk = server->connect("");
        });
        // Wait for the server to start listening
        std::this_thread::sleep_for(50ms);
        if (!client->connect("")) {
            serverThread.join();
            return false;
        }
        serverThread.join();
        if (!serverOk.load()) return false;

        server->startReceiving();  // Trigger accept
        client->startReceiving();
        std::this_thread::sleep_for(100ms);
        return true;
    }

    std::string path;
    std::unique_ptr<UnixSocketChannel> server;
    std::unique_ptr<UnixSocketChannel> client;
    std::unique_ptr<MessageCollector> serverCollector;
    std::unique_ptr<MessageCollector> clientCollector;
};

TEST_F(UnixSocketChannelTestEnv, ConnectAndStates) {
    ASSERT_TRUE(connectPair());
    EXPECT_TRUE(server->isConnected());
    EXPECT_TRUE(client->isConnected());
}

TEST_F(UnixSocketChannelTestEnv, ClientToServerRequest) {
    ASSERT_TRUE(connectPair());

    uint64_t id = client->sendRequest("test.method", R"({"key":"value"})");
    EXPECT_GT(id, 0u);

    ASSERT_TRUE(serverCollector->waitFor(1));
    auto msg = serverCollector->at(0);
    EXPECT_EQ(msg.type, IpcMessageType::Request);
    EXPECT_EQ(msg.method, "test.method");
    EXPECT_EQ(msg.id, id);
    EXPECT_NE(msg.payload.find("value"), std::string::npos);
}

TEST_F(UnixSocketChannelTestEnv, ClientToServerEvent) {
    ASSERT_TRUE(connectPair());

    EXPECT_TRUE(client->sendEvent("some.event", R"({"n":1})"));
    ASSERT_TRUE(serverCollector->waitFor(1));
    auto msg = serverCollector->at(0);
    EXPECT_EQ(msg.type, IpcMessageType::Event);
    EXPECT_EQ(msg.method, "some.event");
    EXPECT_EQ(msg.id, 0u);
}

TEST_F(UnixSocketChannelTestEnv, ServerToClientResponse) {
    ASSERT_TRUE(connectPair());

    client->sendRequest("ping", "{}");

    IpcMessage response;
    response.type = IpcMessageType::Response;
    response.method = "ping";
    response.payload = R"({"ok":true})";
    response.id = 1;
    ASSERT_TRUE(server->send(response));

    ASSERT_TRUE(clientCollector->waitFor(1));
    auto msg = clientCollector->at(0);
    EXPECT_EQ(msg.type, IpcMessageType::Response);
    EXPECT_EQ(msg.method, "ping");
    EXPECT_NE(msg.payload.find("ok"), std::string::npos);
}

TEST_F(UnixSocketChannelTestEnv, MultipleMessagesInOrder) {
    ASSERT_TRUE(connectPair());

    for (int i = 0; i < 10; ++i) {
        client->sendRequest("m" + std::to_string(i), "{}");
    }
    ASSERT_TRUE(serverCollector->waitFor(10));
    for (int i = 0; i < 10; ++i) {
        EXPECT_EQ(serverCollector->at(i).method, "m" + std::to_string(i));
    }
}

TEST_F(UnixSocketChannelTestEnv, SequentialRequestIds) {
    ASSERT_TRUE(connectPair());

    uint64_t id1 = client->sendRequest("a", "{}");
    uint64_t id2 = client->sendRequest("b", "{}");
    EXPECT_EQ(id2, id1 + 1);
}

TEST_F(UnixSocketChannelTestEnv, PayloadWithStringFallback) {
    ASSERT_TRUE(connectPair());

    // A non-JSON payload should be serialized verbatim
    client->sendRequest("raw", "not-a-json-payload");
    ASSERT_TRUE(serverCollector->waitFor(1));
    auto msg = serverCollector->at(0);
    EXPECT_EQ(msg.method, "raw");
    EXPECT_EQ(msg.payload, "not-a-json-payload");
}

TEST_F(UnixSocketChannelTestEnv, DisconnectPropagatesToPeer) {
    ASSERT_TRUE(connectPair());

    client->disconnect();
    EXPECT_FALSE(client->isConnected());

    // The server receiving thread should notice connection closure and exit
    std::this_thread::sleep_for(200ms);
    server->disconnect();
    EXPECT_FALSE(server->isConnected());
}

TEST_F(UnixSocketChannelTestEnv, StartReceivingIdempotent) {
    ASSERT_TRUE(connectPair());

    // Repeated startReceiving must not start a second thread
    server->startReceiving();
    client->startReceiving();
    std::this_thread::sleep_for(50ms);

    client->sendRequest("x", "{}");
    EXPECT_TRUE(serverCollector->waitFor(1));
}

TEST_F(UnixSocketChannelTestEnv, StopReceivingWithoutStartIsSafe) {
    // Truly "stop without startReceiving": only establish a connection, do not start the receiving thread.
    // The receiving thread blocks in recv() with no timeout; calling stopReceiving raw while the peer is
    // alive would hang forever in join -- which is why disconnect() shuts down before stopReceiving.
    // This case therefore only verifies that stop is a safe no-op with no receiving thread.
    std::atomic<bool> serverOk{false};
    std::thread serverThread([&] {
        serverOk = server->connect("");
    });
    // Wait for the server to start listening
    std::this_thread::sleep_for(50ms);
    ASSERT_TRUE(client->connect(""));
    serverThread.join();
    ASSERT_TRUE(serverOk.load());

    EXPECT_NO_THROW(client->stopReceiving());
    // Safe destruction even after disconnect
    client->disconnect();
    server->disconnect();
}

TEST_F(UnixSocketChannelTestEnv, SocketFileRemovedOnServerDisconnect) {
    ASSERT_TRUE(connectPair());
    client->disconnect();
    server->disconnect();
    EXPECT_FALSE(std::filesystem::exists(path));
}

// ========== batch-10 coverage: error callback / serialization boundary / raw frame injection / SIGPIPE ==========

namespace {

// Raw socket client bypassing IpcMessage: sends length-prefixed frames directly to inject
// malformed input the protocol layer cannot construct (zero-length frame / non-JSON body)
class RawSocketClient {
public:
    explicit RawSocketClient(const std::string& path) {
        fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd_ < 0) return;
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
        if (::connect(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }
    ~RawSocketClient() {
        if (fd_ >= 0) ::close(fd_);
    }
    bool valid() const { return fd_ >= 0; }

    // 4-byte little-endian length prefix + body
    void sendFrame(const std::string& body) const {
        uint32_t len = static_cast<uint32_t>(body.size());
        std::string frame(reinterpret_cast<const char*>(&len), sizeof(len));
        frame += body;
        size_t off = 0;
        while (off < frame.size()) {
            ssize_t n = ::send(fd_, frame.data() + off, frame.size() - off, 0);
            if (n <= 0) break;
            off += static_cast<size_t>(n);
        }
    }

private:
    int fd_ = -1;
};

} // namespace

TEST_F(UnixSocketChannelTestEnv, ErrorCallbackFiresOnConnectFailure) {
    // setErrorCallback had no callers before; it fires when a failed connect calls setState(Error)
    UnixSocketChannel dead(false, path + ".missing");
    std::atomic<bool> fired{false};
    std::string received;
    dead.setErrorCallback([&](const std::string& msg) {
        fired = true;
        received = msg;
    });
    EXPECT_FALSE(dead.connect(""));
    EXPECT_EQ(dead.getState(), IpcState::Error);
    EXPECT_TRUE(fired.load());
    EXPECT_NE(received.find(".missing"), std::string::npos);
}

TEST_F(UnixSocketChannelTestEnv, EmptyPayloadSerializedAsObject) {
    // serializeMessage empty payload -> j["payload"]=object branch previously unreached
    ASSERT_TRUE(connectPair());
    EXPECT_GT(client->sendRequest("empty.payload", ""), 0u);
    ASSERT_TRUE(serverCollector->waitFor(1));
    EXPECT_EQ(serverCollector->at(0).method, "empty.payload");
}

TEST_F(UnixSocketChannelTestEnv, MalformedJsonYieldsErrorMessage) {
    // Bad JSON frame -> deserializeMessage exception branch -> Error message into callback
    server->connect("");
    RawSocketClient raw(path);
    ASSERT_TRUE(raw.valid());
    server->startReceiving();  // Accept the raw client
    std::this_thread::sleep_for(100ms);

    raw.sendFrame("{{{not-json-at-all");
    ASSERT_TRUE(serverCollector->waitFor(1));
    EXPECT_EQ(serverCollector->at(0).type, IpcMessageType::Error);
}

TEST_F(UnixSocketChannelTestEnv, ZeroLengthFrameDropsConnection) {
    // Zero-length frame -> receiveLoop length check breaks -> channel goes Disconnected
    server->connect("");
    RawSocketClient raw(path);
    ASSERT_TRUE(raw.valid());
    server->startReceiving();
    std::this_thread::sleep_for(100ms);
    ASSERT_TRUE(server->isConnected());

    raw.sendFrame("");
    for (int i = 0; i < 40 && server->isConnected(); ++i) {
        std::this_thread::sleep_for(25ms);
    }
    EXPECT_FALSE(server->isConnected());
}

TEST_F(UnixSocketChannelTestEnv, SendAfterPeerDisconnectFailsGracefully) {
    // SIGPIPE fix regression: after peer disconnect, send must return false and set Error
    // (MSG_NOSIGNAL / SO_NOSIGPIPE masked) rather than default SIGPIPE killing the whole
    // test process. No receiving thread is started here: a thread blocked in recv() with no timeout
    // would hang forever if stopReceiving were called raw while the peer is alive (see the existing
    // StopReceivingWithoutStartIsSafe case comment); here server disconnect shuts down before stop so
    // the thread exits cleanly on EOF, and the client has no receiving thread to preempt the state with Disconnected.
    ASSERT_TRUE(server->connect(""));
    ASSERT_TRUE(client->connect(""));
    server->startReceiving();  // Accept only; keep the client Connected
    std::this_thread::sleep_for(100ms);
    ASSERT_TRUE(client->isConnected());

    server->disconnect();

    IpcMessage msg;
    msg.type = IpcMessageType::Request;
    msg.method = "after.peer.close";
    EXPECT_FALSE(client->send(msg));
    EXPECT_EQ(client->getState(), IpcState::Error);
}

// ========== fd exhaustion injection (RLIMIT_NOFILE clamp + fill) ==========
// Covers both socket() failure defense legs in createServer / connectToServer --
// complementary to Bind failure (existing ServerBindFailureSetsError). Injection discipline matches
// clipboard_fault_coverage_test: if the prerequisite probe fails (socket still creatable), always
// GTEST_SKIP instead of a false failure; FdTableFiller RAII restores the limit.

TEST(UnixSocketChannelFdExhaustionTest, ServerSocketCreationFailureFailsGracefully) {
    wingman::testutils::FdTableFiller filler;
    if (!filler.socketStillFails()) GTEST_SKIP() << "fd injection prerequisite failed (socket still creatable)";

    const std::string path = makeSocketPath();
    UnixSocketChannel server(true, path);
    bool errored = false;
    server.setErrorCallback([&errored](const std::string&) { errored = true; });

    EXPECT_FALSE(server.connect(""));
    EXPECT_EQ(server.getState(), IpcState::Error);
    EXPECT_TRUE(errored);
}

TEST(UnixSocketChannelFdExhaustionTest, ClientSocketCreationFailureFailsGracefully) {
    wingman::testutils::FdTableFiller filler;
    if (!filler.socketStillFails()) GTEST_SKIP() << "fd injection prerequisite failed (socket still creatable)";

    // connectToServer's first statement is socket() -- no real server needs to be listening
    const std::string path = makeSocketPath();
    UnixSocketChannel client(false, path);

    EXPECT_FALSE(client.connect(""));
    EXPECT_EQ(client.getState(), IpcState::Error);
}

TEST_F(UnixSocketChannelTestEnv, RestartReceivingAfterPeerLossDoesNotReacceptOrHang) {
    // Receiving-thread restart path: after a session is accepted (serverAccepted_ set), restart receiving;
    // acceptServerClient takes the "already accepted, return" early exit instead of accepting again --
    // listenFd was closed after the first accept, so re-accept would hit an invalid fd; the old session
    // is gone with the peer disconnect, so the restarted thread should exit rather than hang (recv has
    // no timeout, so exiting only when state is no longer Connected is the safe shape).
    ASSERT_TRUE(connectPair());

    IpcMessage msg;
    msg.type = IpcMessageType::Event;
    msg.method = "before.restart";
    ASSERT_TRUE(client->send(msg));
    ASSERT_TRUE(serverCollector->waitFor(1));

    // Peer disconnect -> server receiving thread exits cleanly on EOF and sets Disconnected
    client->disconnect();
    for (int i = 0; i < 40 && server->isConnected(); ++i) {
        std::this_thread::sleep_for(50ms);
    }
    ASSERT_FALSE(server->isConnected());

    server->stopReceiving();  // Join the already-exited thread, returns immediately
    server->startReceiving(); // Restart -> acceptServerClient early exit + loop ends immediately
    std::this_thread::sleep_for(150ms);
    server->stopReceiving();  // If the restarted thread does not exit, this hangs -> test failure

    EXPECT_FALSE(server->isConnected());
}

#endif // !defined(_WIN32)
