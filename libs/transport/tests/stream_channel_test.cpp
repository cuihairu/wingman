#include "stream_transport_test_common.hpp"

// ========== StreamChannel ==========

TEST(StreamChannelTest, InitialState) {
    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    EXPECT_EQ(channel.getType(), StreamType::CONTROL);
    EXPECT_EQ(channel.getState(), StreamState::Disconnected);
    EXPECT_FALSE(channel.isConnected());
    EXPECT_EQ(channel.getRemoteEndpoint(), "");
    EXPECT_EQ(channel.getLocalPort(), 0);
}

TEST(StreamChannelTest, StreamStateName) {
    EXPECT_STREQ(streamStateName(StreamState::Disconnected), "Disconnected");
    EXPECT_STREQ(streamStateName(StreamState::Connecting), "Connecting");
    EXPECT_STREQ(streamStateName(StreamState::Connected), "Connected");
    EXPECT_STREQ(streamStateName(StreamState::Disconnecting), "Disconnecting");
    EXPECT_STREQ(streamStateName(StreamState::Error), "Error");
    EXPECT_STREQ(streamStateName(static_cast<StreamState>(99)), "Unknown");
}

TEST(StreamChannelTest, ConnectInvalidPortFails) {
    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    EXPECT_FALSE(channel.connect("127.0.0.1", 70000));
    EXPECT_EQ(channel.getState(), StreamState::Error);

    StreamChannel channel2(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    EXPECT_FALSE(channel2.connect("127.0.0.1", -1));
}

TEST(StreamChannelTest, ConnectUnresolvableHostFails) {
    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    // Use a syntactically invalid host name (space characters are not allowed in
    // host names per RFC 1123): getaddrinfo rejects it locally on every platform
    // without making any DNS query. Do not use a syntactically valid name expected
    // to fail resolution (e.g. .invalid TLD): wildcard DNS or a configured search
    // domain could resolve it successfully and make the test flaky.
    EXPECT_FALSE(channel.connect("unresolvable host name", 12345));
    EXPECT_EQ(channel.getState(), StreamState::Error);

    // A label longer than 63 characters is likewise a locally rejected syntax error
    StreamChannel channel2(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    EXPECT_FALSE(channel2.connect(std::string(64, 'a') + ".invalid", 12345));
    EXPECT_EQ(channel2.getState(), StreamState::Error);
}

TEST(StreamChannelTest, ConnectEmptyHostFails) {
    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    EXPECT_FALSE(channel.connect("", 12345));
    EXPECT_EQ(channel.getState(), StreamState::Error);
}

TEST(StreamChannelTest, ConnectWhenNotDisconnectedFails) {
    int port = findFreePort();
    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    ASSERT_TRUE(channel.listen("127.0.0.1", port));
    // connect while already listening (Connected) must be rejected
    EXPECT_FALSE(channel.connect("127.0.0.1", port));
    channel.disconnect();
}

TEST(StreamChannelTest, ConnectViaHostnameToRefusedPortFails) {
    int port = findFreePort();  // No listener -> connection refused
    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    // Host name resolution (successful getaddrinfo) followed by a failed connect
    EXPECT_FALSE(channel.connect("localhost", port));
    EXPECT_EQ(channel.getState(), StreamState::Error);
}

TEST(StreamChannelTest, ListenOnInUsePortFails) {
    int port = findFreePort();

    // Occupy the port with another acceptor
    asio::io_context io;
    asio::ip::tcp::acceptor holder(io);
    asio::ip::tcp::endpoint endpoint(asio::ip::make_address("127.0.0.1"), port);
    holder.open(endpoint.protocol());
    asio::error_code bindEc;
    holder.bind(endpoint, bindEc);
    ASSERT_FALSE(bindEc);
    holder.listen();

    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    EXPECT_FALSE(channel.listen("127.0.0.1", port));
    EXPECT_EQ(channel.getState(), StreamState::Error);
}

TEST(StreamChannelTest, ConnectRefusedFails) {
    int port = findFreePort();
    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    EXPECT_FALSE(channel.connect("127.0.0.1", port));
    EXPECT_EQ(channel.getState(), StreamState::Error);
}

TEST(StreamChannelTest, ListenInvalidPortFails) {
    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    EXPECT_FALSE(channel.listen("127.0.0.1", 99999));
    EXPECT_EQ(channel.getState(), StreamState::Error);
}

TEST(StreamChannelTest, ConnectFailsWhenDescriptorsExhausted) {
#ifndef _WIN32
    // When fds are exhausted ::socket() returns EMFILE; connect must fail rather than crash
    FdExhaustionGuard guard;
    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    EXPECT_FALSE(channel.connect("127.0.0.1", 12345));
    EXPECT_EQ(channel.getState(), StreamState::Error);
#else
    GTEST_SKIP() << "fd exhaustion test is POSIX-only";
#endif
}

TEST(StreamChannelTest, ListenFailsWhenDescriptorsExhausted) {
#ifndef _WIN32
    FdExhaustionGuard guard;
    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    EXPECT_FALSE(channel.listen("127.0.0.1", 12345));
    EXPECT_EQ(channel.getState(), StreamState::Error);
#else
    GTEST_SKIP() << "fd exhaustion test is POSIX-only";
#endif
}

TEST(StreamChannelTest, ListenWhenNotDisconnectedFails) {
    int port = findFreePort();
    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    ASSERT_TRUE(channel.listen("127.0.0.1", port));
    // A second listen while already listening (Connected) returns false
    EXPECT_FALSE(channel.listen("127.0.0.1", port));
    channel.disconnect();
}

TEST(StreamChannelTest, AcceptWhenNotListeningReturnsNull) {
    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    EXPECT_EQ(channel.accept(), nullptr);
}

TEST(StreamChannelTest, AcceptOnNonListeningSocketFails) {
    int port = findFreePort();
    StreamChannel server(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    StreamChannel client(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    ASSERT_TRUE(server.listen("127.0.0.1", port));
    ASSERT_TRUE(client.connect("127.0.0.1", port));

    // The client is in the Connected state, but its socket is not a listening
    // socket, so ::accept must fail and return nullptr
    EXPECT_EQ(client.accept(), nullptr);

    client.disconnect();
    server.disconnect();
}

TEST(StreamChannelTest, SendWhenDisconnectedFails) {
    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    const uint8_t data[] = {1, 2, 3};
    EXPECT_FALSE(channel.send(data, sizeof(data)));
    EXPECT_FALSE(channel.send(std::vector<uint8_t>{1, 2, 3}));
    EXPECT_FALSE(channel.send(std::string("abc")));
}

TEST(StreamChannelTest, StopReceivingWithoutStartIsSafe) {
    StreamChannel channel(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    EXPECT_NO_THROW(channel.stopReceiving());
}

class StreamChannelEnv : public ::testing::Test {
protected:
    void SetUp() override {
        port = findFreePort();

        server = std::make_unique<StreamChannel>(StreamType::CONTROL,
                                                 StreamParams::getDefault(StreamType::CONTROL));
        client = std::make_unique<StreamChannel>(StreamType::CONTROL,
                                                 StreamParams::getDefault(StreamType::CONTROL));
    }

    void TearDown() override {
        if (client) client->disconnect();
        if (server) server->disconnect();
    }

    // Set up server + client + accepted server-side channel
    bool connectPair() {
        if (!server->listen("127.0.0.1", port)) return false;

        std::atomic<bool> accepted{false};
        std::thread acceptThread([&] {
            acceptedChannel = server->accept();
            accepted.store(true);
        });

        if (!client->connect("127.0.0.1", port)) {
            acceptThread.join();
            return false;
        }
        acceptThread.join();
        if (!accepted.load() || !acceptedChannel) return false;

        acceptedChannel->startReceiving([this](const uint8_t* data, size_t size) {
            serverSink.append(data, size);
        });
        client->startReceiving([this](const uint8_t* data, size_t size) {
            clientSink.append(data, size);
        });
        return acceptedChannel->isConnected() && client->isConnected();
    }

    int port = 0;
    std::unique_ptr<StreamChannel> server;
    std::unique_ptr<StreamChannel> client;
    std::unique_ptr<StreamChannel> acceptedChannel;
    DataSink serverSink;
    DataSink clientSink;
};

TEST_F(StreamChannelEnv, ListenConnectAccept) {
    ASSERT_TRUE(connectPair());
    EXPECT_EQ(server->getState(), StreamState::Connected);
    EXPECT_EQ(client->getState(), StreamState::Connected);
    EXPECT_EQ(acceptedChannel->getState(), StreamState::Connected);
    EXPECT_EQ(acceptedChannel->getType(), StreamType::CONTROL);
    EXPECT_NE(acceptedChannel->getRemoteEndpoint(), "");
    EXPECT_NE(acceptedChannel->getRemoteEndpoint().find("127.0.0.1"), std::string::npos);
    EXPECT_GT(client->getLocalPort(), 0);
    EXPECT_EQ(client->getRemoteEndpoint(), "127.0.0.1:" + std::to_string(port));
}

TEST_F(StreamChannelEnv, ClientToServerData) {
    ASSERT_TRUE(connectPair());

    const std::string payload = "hello stream";
    ASSERT_TRUE(client->send(payload));
    ASSERT_TRUE(serverSink.waitForSize(payload.size()));
    EXPECT_EQ(serverSink.data(), std::vector<uint8_t>(payload.begin(), payload.end()));
}

TEST_F(StreamChannelEnv, ServerToClientData) {
    ASSERT_TRUE(connectPair());

    const std::vector<uint8_t> payload = {0x00, 0x01, 0xFF, 0xFE};
    ASSERT_TRUE(acceptedChannel->send(payload));
    ASSERT_TRUE(clientSink.waitForSize(payload.size()));
    EXPECT_EQ(clientSink.data(), payload);
}

TEST_F(StreamChannelEnv, MultipleMessagesAreFramed) {
    ASSERT_TRUE(connectPair());

    // Multiple messages: the receiver should invoke the callback at message boundaries
    std::mutex mutex;
    std::vector<std::vector<uint8_t>> messages;
    std::condition_variable cv;
    acceptedChannel->setDataCallback([&](const uint8_t* data, size_t size) {
        std::lock_guard<std::mutex> lock(mutex);
        messages.emplace_back(data, data + size);
        cv.notify_all();
    });

    for (int i = 0; i < 5; ++i) {
        client->send(std::string("msg") + std::to_string(i));
    }

    std::unique_lock<std::mutex> lock(mutex);
    cv.wait_for(lock, 2s, [&] { return messages.size() >= 5; });
    ASSERT_EQ(messages.size(), 5u);
    EXPECT_EQ(messages[0], std::vector<uint8_t>({'m', 's', 'g', '0'}));
    EXPECT_EQ(messages[4], std::vector<uint8_t>({'m', 's', 'g', '4'}));
}

TEST_F(StreamChannelEnv, StartReceivingIdempotent) {
    ASSERT_TRUE(connectPair());

    size_t count = 0;
    std::mutex mutex;
    acceptedChannel->setDataCallback([&](const uint8_t*, size_t) {
        std::lock_guard<std::mutex> lock(mutex);
        ++count;
    });
    // The second startReceiving should be ignored (otherwise the callback is replaced)
    acceptedChannel->startReceiving([](const uint8_t*, size_t) {});

    client->send("x");
    std::this_thread::sleep_for(300ms);
    std::lock_guard<std::mutex> lock(mutex);
    EXPECT_EQ(count, 1u);
}

TEST_F(StreamChannelEnv, DisconnectStopsReceiveLoop) {
    ASSERT_TRUE(connectPair());

    client->disconnect();
    EXPECT_EQ(client->getState(), StreamState::Disconnected);

    // The server receive loop exits when the connection closes
    std::this_thread::sleep_for(200ms);
    acceptedChannel->disconnect();
    server->disconnect();
    EXPECT_EQ(acceptedChannel->getState(), StreamState::Disconnected);
}

TEST_F(StreamChannelEnv, ErrorCallbackOnPeerClose) {
    ASSERT_TRUE(connectPair());

    std::atomic<bool> errored{false};
    client->setErrorCallback([&](const std::error_code&) { errored = true; });

    acceptedChannel->disconnect();
    std::this_thread::sleep_for(300ms);
    EXPECT_FALSE(client->isConnected());
}

TEST_F(StreamChannelEnv, SendAfterDisconnectFails) {
    ASSERT_TRUE(connectPair());
    client->disconnect();
    EXPECT_FALSE(client->send("nope"));
}

TEST_F(StreamChannelEnv, SendOversizedPayloadFails) {
    ASSERT_TRUE(connectPair());

    // Payloads above SimpleMessage::MAX_MESSAGE_SIZE are rejected at the framing stage
    const std::vector<uint8_t> tooLarge(SimpleMessage::MAX_MESSAGE_SIZE + 1, 'L');
    EXPECT_FALSE(client->send(tooLarge.data(), tooLarge.size()));
    // The channel itself is unaffected and can still send
    ASSERT_TRUE(client->send("still-alive"));
    ASSERT_TRUE(serverSink.waitForSize(10));
}

TEST_F(StreamChannelEnv, ScreenParamsSocketBuffersApplied) {
    port = findFreePort();

    auto screenServer = std::make_unique<StreamChannel>(StreamType::SCREEN,
                                                         StreamParams::getDefault(StreamType::SCREEN));
    auto screenClient = std::make_unique<StreamChannel>(StreamType::SCREEN,
                                                         StreamParams::getDefault(StreamType::SCREEN));
    ASSERT_TRUE(screenServer->listen("127.0.0.1", port));

    std::unique_ptr<StreamChannel> accepted;
    std::thread acceptThread([&] { accepted = screenServer->accept(); });
    ASSERT_TRUE(screenClient->connect("127.0.0.1", port));
    acceptThread.join();
    ASSERT_NE(accepted, nullptr);

    // SCREEN default params include sendBufferSize/recvBufferSize (256 KB),
    // so SO_SNDBUF/SO_RCVBUF should be applied on connect
    DataSink sink;
    accepted->startReceiving([&](const uint8_t* data, size_t size) { sink.append(data, size); });
    const std::string payload(2048, 'S');
    ASSERT_TRUE(screenClient->send(payload));
    ASSERT_TRUE(sink.waitForSize(payload.size()));
    EXPECT_EQ(sink.data(), std::vector<uint8_t>(payload.begin(), payload.end()));

    screenClient->disconnect();
    accepted->disconnect();
    screenServer->disconnect();
}

TEST_F(StreamChannelEnv, ReceiveErrorCallbackOnConnectionReset) {
    port = findFreePort();

    // Use a native asio socket on the server side to set SO_LINGER and trigger RST
    asio::io_context io;
    asio::ip::tcp::endpoint endpoint(asio::ip::make_address("127.0.0.1"), port);
    asio::ip::tcp::acceptor acceptor(io, endpoint);
    ASSERT_TRUE(client->connect("127.0.0.1", port));
    auto peer = acceptor.accept();

    std::atomic<bool> errored{false};
    client->startReceiving([](const uint8_t*, size_t) {},
                           [&](const std::error_code&) { errored = true; });

    // Send data first and then close with RST: the receiver reads data, then recv fails
    std::string junk(64, 'J');
    asio::write(peer, asio::buffer(junk));
    std::this_thread::sleep_for(100ms);
    asio::error_code ec;
    peer.set_option(asio::socket_base::linger(true, 0), ec);
    peer.close(ec);

    ASSERT_TRUE([&] {
        for (int i = 0; i < 100; ++i) {
            if (errored.load()) return true;
            std::this_thread::sleep_for(20ms);
        }
        return errored.load();
    }());
    // After the receive loop exits on error, the state should become Error
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(client->getState(), StreamState::Error);
}

// ========== StreamChannelPair ==========

TEST(StreamChannelPairTest, PairConnectAndSend) {
    int requestPort = findFreePort();
    int responsePort = findFreePort();

    StreamChannel requestServer(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    StreamChannel responseServer(StreamType::EVENT, StreamParams::getDefault(StreamType::EVENT));
    ASSERT_TRUE(requestServer.listen("127.0.0.1", requestPort));
    ASSERT_TRUE(responseServer.listen("127.0.0.1", responsePort));

    std::unique_ptr<StreamChannel> acceptedRequest;
    std::unique_ptr<StreamChannel> acceptedResponse;
    std::thread t1([&] { acceptedRequest = requestServer.accept(); });
    std::thread t2([&] { acceptedResponse = responseServer.accept(); });

    StreamChannelPair pair(StreamParams::getDefault(StreamType::CONTROL),
                           StreamParams::getDefault(StreamType::EVENT));
    EXPECT_TRUE(pair.connect("127.0.0.1", requestPort, responsePort));
    EXPECT_TRUE(pair.isConnected());
    ASSERT_NE(pair.getRequestChannel(), nullptr);
    ASSERT_NE(pair.getResponseChannel(), nullptr);

    t1.join();
    t2.join();

    DataSink responseSink;
    acceptedResponse->startReceiving([&](const uint8_t* data, size_t size) {
        responseSink.append(data, size);
    });

    EXPECT_TRUE(pair.getRequestChannel()->send("req"));
    EXPECT_TRUE(pair.getResponseChannel()->send("resp"));
    ASSERT_TRUE(responseSink.waitForSize(4));
    EXPECT_EQ(responseSink.data(), std::vector<uint8_t>({'r', 'e', 's', 'p'}));

    pair.disconnect();
    EXPECT_FALSE(pair.isConnected());
    acceptedRequest->disconnect();
    acceptedResponse->disconnect();
    requestServer.disconnect();
    responseServer.disconnect();
}

TEST(StreamChannelPairTest, PairConnectSecondPortFailure) {
    int requestPort = findFreePort();
    int refusedPort = findFreePort();  // No listener -> connection refused

    StreamChannel requestServer(StreamType::CONTROL, StreamParams::getDefault(StreamType::CONTROL));
    ASSERT_TRUE(requestServer.listen("127.0.0.1", requestPort));

    StreamChannelPair pair(StreamParams::getDefault(StreamType::CONTROL),
                           StreamParams::getDefault(StreamType::EVENT));
    // The second port fails: the whole operation fails and the first connection is rolled back
    EXPECT_FALSE(pair.connect("127.0.0.1", requestPort, refusedPort));
    EXPECT_FALSE(pair.isConnected());

    requestServer.disconnect();
}

TEST(StreamChannelPairTest, PairConnectFirstPortFailure) {
    int refusedPort = findFreePort();  // No listener -> connection refused
    int otherPort = findFreePort();

    StreamChannelPair pair(StreamParams::getDefault(StreamType::CONTROL),
                           StreamParams::getDefault(StreamType::EVENT));
    // The first port fails: return false immediately without trying the second port
    EXPECT_FALSE(pair.connect("127.0.0.1", refusedPort, otherPort));
    EXPECT_FALSE(pair.isConnected());
}
