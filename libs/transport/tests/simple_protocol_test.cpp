/**
 * Simple Protocol Tests
 * Simplified network protocol unit tests
 */

#include <gtest/gtest.h>
#include "wingman/transport/simple_protocol.hpp"
#include <asio.hpp>
#include <cstring>
#include <memory>
#include <thread>
#include <chrono>
#include <vector>

using namespace wingman::transport;

// ========== SimpleMessage tests ==========

TEST(SimpleMessageTest, CreateEmptyMessage) {
    std::vector<uint8_t> empty;
    auto msg = SimpleMessage::create(empty);
    ASSERT_NE(msg, nullptr);
    EXPECT_EQ(msg->size(), 0);
}

TEST(SimpleMessageTest, CreateFromString) {
    const std::string testStr = "Hello, Wingman!";
    auto msg = SimpleMessage::create(testStr);

    ASSERT_NE(msg, nullptr);
    EXPECT_EQ(msg->size(), testStr.size());
    EXPECT_EQ(msg->getPayloadAsString(), testStr);
}

TEST(SimpleMessageTest, CreateFromVector) {
    std::vector<uint8_t> data = {1, 2, 3, 4, 5};
    auto msg = SimpleMessage::create(data);

    ASSERT_NE(msg, nullptr);
    EXPECT_EQ(msg->size(), 5);
    EXPECT_EQ(msg->getPayload(), data);
}

TEST(SimpleMessageTest, CreateTooLargeMessage) {
    // Create a message larger than MAX_MESSAGE_SIZE
    std::vector<uint8_t> tooLarge(SimpleMessage::MAX_MESSAGE_SIZE + 1, 0);
    auto msg = SimpleMessage::create(tooLarge);
    EXPECT_EQ(msg, nullptr);
}

TEST(SimpleMessageTest, SerializeDeserialize) {
    const std::string originalData = "Test payload for serialization";
    auto original = SimpleMessage::create(originalData);

    // Serialize
    auto buffer = original->serialize();
    EXPECT_EQ(buffer.size(), SimpleMessage::LENGTH_SIZE + originalData.size());

    // Verify the length field (first 4 bytes)
    uint32_t length;
    std::memcpy(&length, buffer.data(), SimpleMessage::LENGTH_SIZE);
    length = Protocol::networkToHost32(length);
    EXPECT_EQ(length, originalData.size());
}

// ========== MessageReceiver tests ==========

TEST(MessageReceiverTest, ReceiveCompleteMessage) {
    const std::string testData = "Complete message";

    // Build one complete message [length][data]
    std::vector<uint8_t> buffer;
    uint32_t length = Protocol::hostToNetwork32(static_cast<uint32_t>(testData.size()));
    const uint8_t* lengthPtr = reinterpret_cast<const uint8_t*>(&length);
    buffer.insert(buffer.end(), lengthPtr, lengthPtr + SimpleMessage::LENGTH_SIZE);
    buffer.insert(buffer.end(), testData.begin(), testData.end());

    MessageReceiver receiver;
    auto messages = receiver.receive(buffer.data(), buffer.size());

    ASSERT_EQ(messages.size(), 1);
    EXPECT_EQ(messages[0]->getPayloadAsString(), testData);
    EXPECT_EQ(receiver.getBufferSize(), 0);  // Should be fully consumed
}

TEST(MessageReceiverTest, ReceiveMultipleMessages) {
    std::vector<uint8_t> buffer;

    // First message
    const std::string msg1 = "First";
    uint32_t len1 = Protocol::hostToNetwork32(static_cast<uint32_t>(msg1.size()));
    buffer.insert(buffer.end(), reinterpret_cast<uint8_t*>(&len1),
                 reinterpret_cast<uint8_t*>(&len1) + SimpleMessage::LENGTH_SIZE);
    buffer.insert(buffer.end(), msg1.begin(), msg1.end());

    // Second message
    const std::string msg2 = "Second";
    uint32_t len2 = Protocol::hostToNetwork32(static_cast<uint32_t>(msg2.size()));
    buffer.insert(buffer.end(), reinterpret_cast<uint8_t*>(&len2),
                 reinterpret_cast<uint8_t*>(&len2) + SimpleMessage::LENGTH_SIZE);
    buffer.insert(buffer.end(), msg2.begin(), msg2.end());

    MessageReceiver receiver;
    auto messages = receiver.receive(buffer.data(), buffer.size());

    ASSERT_EQ(messages.size(), 2);
    EXPECT_EQ(messages[0]->getPayloadAsString(), msg1);
    EXPECT_EQ(messages[1]->getPayloadAsString(), msg2);
}

TEST(MessageReceiverTest, ReceivePartialMessage) {
    const std::string testData = "Partial message test";

    // Send only the length field
    uint32_t length = Protocol::hostToNetwork32(static_cast<uint32_t>(testData.size()));
    std::vector<uint8_t> partialData;
    partialData.insert(partialData.end(), reinterpret_cast<uint8_t*>(&length),
                      reinterpret_cast<uint8_t*>(&length) + SimpleMessage::LENGTH_SIZE);
    // Send only half of the payload
    partialData.insert(partialData.end(), testData.begin(),
                      testData.begin() + testData.size() / 2);

    MessageReceiver receiver;
    auto messages = receiver.receive(partialData.data(), partialData.size());

    // No complete message yet
    EXPECT_EQ(messages.size(), 0);
    EXPECT_GT(receiver.getBufferSize(), 0);  // Data remains in the buffer

    // Send the remaining data
    std::vector<uint8_t> remainingData(testData.begin() + testData.size() / 2,
                                       testData.end());
    messages = receiver.receive(remainingData.data(), remainingData.size());

    // Now there should be one complete message
    ASSERT_EQ(messages.size(), 1);
    EXPECT_EQ(messages[0]->getPayloadAsString(), testData);
}

TEST(MessageReceiverTest, ReceiveWithExtraData) {
    // Layout: [complete message] [extra data]
    // Extra data must be shorter than LENGTH_SIZE, or it will be parsed as a length prefix
    const std::string msgData = "Message";
    const std::string extraData = "Ex";

    std::vector<uint8_t> buffer;

    // Complete message
    uint32_t len = Protocol::hostToNetwork32(static_cast<uint32_t>(msgData.size()));
    buffer.insert(buffer.end(), reinterpret_cast<uint8_t*>(&len),
                 reinterpret_cast<uint8_t*>(&len) + SimpleMessage::LENGTH_SIZE);
    buffer.insert(buffer.end(), msgData.begin(), msgData.end());

    // Extra data (not a full message)
    buffer.insert(buffer.end(), extraData.begin(), extraData.end());

    MessageReceiver receiver;
    auto messages = receiver.receive(buffer.data(), buffer.size());

    // One message should be parsed, with extra data left in the buffer
    ASSERT_EQ(messages.size(), 1);
    EXPECT_EQ(messages[0]->getPayloadAsString(), msgData);
    EXPECT_EQ(receiver.getBufferSize(), extraData.size());
}

TEST(MessageReceiverTest, ClearBuffer) {
    // Incomplete data (shorter than LENGTH_SIZE so it is not treated as a length prefix)
    std::vector<uint8_t> partialData = {1, 2, 3};

    MessageReceiver receiver;
    receiver.receive(partialData.data(), partialData.size());

    EXPECT_GT(receiver.getBufferSize(), 0);

    receiver.clear();
    EXPECT_EQ(receiver.getBufferSize(), 0);
}

TEST(MessageReceiverTest, ReceiveFromString) {
    const std::string testData = "String test";
    std::vector<uint8_t> buffer;

    uint32_t length = Protocol::hostToNetwork32(static_cast<uint32_t>(testData.size()));
    buffer.insert(buffer.end(), reinterpret_cast<uint8_t*>(&length),
                 reinterpret_cast<uint8_t*>(&length) + SimpleMessage::LENGTH_SIZE);
    buffer.insert(buffer.end(), testData.begin(), testData.end());

    // Convert to a string
    std::string bufferStr(buffer.begin(), buffer.end());

    MessageReceiver receiver;
    auto messages = receiver.receive(bufferStr);

    ASSERT_EQ(messages.size(), 1);
    EXPECT_EQ(messages[0]->getPayloadAsString(), testData);
}

// ========== Protocol helper tests ==========

TEST(ProtocolTest, HostToNetwork32Conversion) {
    // Test conversion on a little-endian machine
    uint32_t host = 0x12345678;
    uint32_t network = Protocol::hostToNetwork32(host);

    // Network byte order should be big-endian
    uint8_t* bytes = reinterpret_cast<uint8_t*>(&network);
    EXPECT_EQ(bytes[0], 0x12);
    EXPECT_EQ(bytes[1], 0x34);
    EXPECT_EQ(bytes[2], 0x56);
    EXPECT_EQ(bytes[3], 0x78);
}

TEST(ProtocolTest, NetworkToHost32Conversion) {
    const uint32_t host_original = 0x12345678;
    // Convert to network byte order and back; the original value should be restored
    uint32_t network = Protocol::hostToNetwork32(host_original);
    uint32_t host = Protocol::networkToHost32(network);

    EXPECT_EQ(host, host_original);

    // Host byte order layout in memory
    uint8_t* bytes = reinterpret_cast<uint8_t*>(&host);
#ifdef __BYTE_ORDER__
    #if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    EXPECT_EQ(bytes[0], 0x78);
    EXPECT_EQ(bytes[1], 0x56);
    EXPECT_EQ(bytes[2], 0x34);
    EXPECT_EQ(bytes[3], 0x12);
    #else
    EXPECT_EQ(bytes[0], 0x12);
    EXPECT_EQ(bytes[1], 0x34);
    EXPECT_EQ(bytes[2], 0x56);
    EXPECT_EQ(bytes[3], 0x78);
    #endif
#endif
}

TEST(ProtocolTest, RoundTripConversion) {
    uint32_t original = 0xDEADBEEF;
    uint32_t network = Protocol::hostToNetwork32(original);
    uint32_t restored = Protocol::networkToHost32(network);
    EXPECT_EQ(original, restored);
}

TEST(ProtocolTest, ZeroConversion) {
    uint32_t zero = 0;
    EXPECT_EQ(Protocol::hostToNetwork32(zero), 0);
    EXPECT_EQ(Protocol::networkToHost32(zero), 0);
}

// ========== Boundary case tests ==========

TEST(MessageReceiverTest, ZeroLengthMessage) {
    std::vector<uint8_t> buffer;

    // A message of length 0
    uint32_t length = Protocol::hostToNetwork32(0);
    buffer.insert(buffer.end(), reinterpret_cast<uint8_t*>(&length),
                 reinterpret_cast<uint8_t*>(&length) + SimpleMessage::LENGTH_SIZE);

    MessageReceiver receiver;
    auto messages = receiver.receive(buffer.data(), buffer.size());

    ASSERT_EQ(messages.size(), 1);
    EXPECT_EQ(messages[0]->size(), 0);
}

TEST(MessageReceiverTest, MaxSizeMessage) {
    // Test the maximum allowed message size
    std::vector<uint8_t> maxData(SimpleMessage::MAX_MESSAGE_SIZE, 'X');

    std::vector<uint8_t> buffer;
    uint32_t length = Protocol::hostToNetwork32(SimpleMessage::MAX_MESSAGE_SIZE);
    buffer.insert(buffer.end(), reinterpret_cast<uint8_t*>(&length),
                 reinterpret_cast<uint8_t*>(&length) + SimpleMessage::LENGTH_SIZE);
    buffer.insert(buffer.end(), maxData.begin(), maxData.end());

    MessageReceiver receiver;
    auto messages = receiver.receive(buffer.data(), buffer.size());

    ASSERT_EQ(messages.size(), 1);
    EXPECT_EQ(messages[0]->size(), SimpleMessage::MAX_MESSAGE_SIZE);
}

TEST(MessageReceiverTest, OversizedMessage) {
    std::vector<uint8_t> buffer;

    // A length that exceeds the maximum size
    uint32_t length = Protocol::hostToNetwork32(SimpleMessage::MAX_MESSAGE_SIZE + 1);
    buffer.insert(buffer.end(), reinterpret_cast<uint8_t*>(&length),
                 reinterpret_cast<uint8_t*>(&length) + SimpleMessage::LENGTH_SIZE);

    MessageReceiver receiver;
    auto messages = receiver.receive(buffer.data(), buffer.size());

    // Should be rejected with the buffer cleared
    EXPECT_EQ(messages.size(), 0);
    EXPECT_EQ(receiver.getBufferSize(), 0);
}

TEST(MessageReceiverTest, EmptyReceive) {
    MessageReceiver receiver;
    auto messages = receiver.receive(reinterpret_cast<const uint8_t*>(""), 0);
    EXPECT_EQ(messages.size(), 0);
}

// ========== Serialization/deserialization tests ==========

TEST(SimpleMessageTest, SerializeEmptyMessage) {
    auto msg = SimpleMessage::create("");
    auto buffer = msg->serialize();

    EXPECT_EQ(buffer.size(), SimpleMessage::LENGTH_SIZE);  // Length field only
}

TEST(SimpleMessageTest, SerializeLargeMessage) {
    std::string largeData(10000, 'A');  // 10KB
    auto msg = SimpleMessage::create(largeData);
    auto buffer = msg->serialize();

    EXPECT_EQ(buffer.size(), SimpleMessage::LENGTH_SIZE + 10000);
}

TEST(MessageReceiverTest, FragmentedReceive) {
    const std::string testData = "Fragmented test data";
    std::vector<uint8_t> buffer;

    uint32_t length = Protocol::hostToNetwork32(static_cast<uint32_t>(testData.size()));
    buffer.insert(buffer.end(), reinterpret_cast<uint8_t*>(&length),
                  reinterpret_cast<uint8_t*>(&length) + SimpleMessage::LENGTH_SIZE);
    buffer.insert(buffer.end(), testData.begin(), testData.end());

    MessageReceiver receiver;

    // Receive one byte at a time
    for (size_t i = 0; i < buffer.size(); ++i) {
        auto messages = receiver.receive(&buffer[i], 1);
        // Only the last byte completes the message
        if (i < buffer.size() - 1) {
            EXPECT_EQ(messages.size(), 0);
        } else {
            EXPECT_EQ(messages.size(), 1);
        }
    }

    EXPECT_EQ(receiver.getBufferSize(), 0);
}

// ========== Protocol socket I/O tests ==========

namespace {

// Loopback TCP connection pair: both ends are blocking sockets with cross-platform native_handle()
class LoopbackPair {
public:
    LoopbackPair() {
        asio::ip::tcp::acceptor acceptor(io_,
            asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0));
        a_ = std::make_unique<asio::ip::tcp::socket>(io_);
        std::thread connector([&] {
            asio::error_code ec;
            a_->connect(acceptor.local_endpoint(), ec);
        });
        b_ = std::make_unique<asio::ip::tcp::socket>(acceptor.accept());
        connector.join();
    }

    Protocol::SocketType aHandle() const { return a_->native_handle(); }
    Protocol::SocketType bHandle() const { return b_->native_handle(); }

    void writeFromB(const uint8_t* data, size_t size) {
        asio::error_code ec;
        asio::write(*b_, asio::buffer(data, size), ec);
    }

    void closeB() {
        asio::error_code ec;
        b_->close(ec);
    }

    void resetBWithLinger() {
        // With SO_LINGER{1,0}, close sends RST instead of FIN
        asio::error_code ec;
        b_->set_option(asio::socket_base::linger(true, 0), ec);
        b_->close(ec);
    }

private:
    asio::io_context io_;
    std::unique_ptr<asio::ip::tcp::socket> a_;
    std::unique_ptr<asio::ip::tcp::socket> b_;
};

std::vector<uint8_t> makeFrame(uint32_t payloadLength) {
    uint32_t n = Protocol::hostToNetwork32(payloadLength);
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&n);
    return std::vector<uint8_t>(p, p + SimpleMessage::LENGTH_SIZE);
}

} // namespace

TEST(ProtocolIOTest, SendMessageReadMessageRoundTrip) {
    LoopbackPair pair;

    auto original = SimpleMessage::create(std::string("round-trip payload"));
    std::error_code ec;
    ASSERT_TRUE(Protocol::sendMessage(pair.bHandle(), *original, ec));
    EXPECT_FALSE(ec);

    auto received = Protocol::readMessage(pair.aHandle(), ec);
    ASSERT_NE(received, nullptr);
    EXPECT_EQ(received->getPayloadAsString(), "round-trip payload");
    EXPECT_FALSE(ec);
}

TEST(ProtocolIOTest, SendMessageReadMessageEmptyPayload) {
    LoopbackPair pair;

    auto original = SimpleMessage::create(std::string{});
    std::error_code ec;
    ASSERT_TRUE(Protocol::sendMessage(pair.bHandle(), *original, ec));

    // Zero-length message: the payload loop should not run
    auto received = Protocol::readMessage(pair.aHandle(), ec);
    ASSERT_NE(received, nullptr);
    EXPECT_EQ(received->size(), 0u);
}

TEST(ProtocolIOTest, ReadMessageAssemblesSplitWrites) {
    LoopbackPair pair;
    using namespace std::chrono_literals;

    const std::string payload = "assembled-from-split-writes";
    auto frame = makeFrame(static_cast<uint32_t>(payload.size()));

    // Send the length field in 2+2 byte chunks to force multiple recv iterations
    pair.writeFromB(frame.data(), 2);
    std::this_thread::sleep_for(20ms);
    pair.writeFromB(frame.data() + 2, 2);
    std::this_thread::sleep_for(20ms);

    // Send the payload in two chunks
    pair.writeFromB(reinterpret_cast<const uint8_t*>(payload.data()), payload.size() / 2);
    std::this_thread::sleep_for(20ms);
    pair.writeFromB(reinterpret_cast<const uint8_t*>(payload.data()) + payload.size() / 2,
                    payload.size() - payload.size() / 2);

    std::error_code ec;
    auto received = Protocol::readMessage(pair.aHandle(), ec);
    ASSERT_NE(received, nullptr);
    EXPECT_EQ(received->getPayloadAsString(), payload);
}

TEST(ProtocolIOTest, SendMessageOnInvalidSocketFails) {
    auto msg = SimpleMessage::create(std::string("data"));
    std::error_code ec;
    EXPECT_FALSE(Protocol::sendMessage(static_cast<Protocol::SocketType>(-1), *msg, ec));
    EXPECT_TRUE(ec);
}

TEST(ProtocolIOTest, ReadMessageOnInvalidSocketFails) {
    std::error_code ec;
    auto msg = Protocol::readMessage(static_cast<Protocol::SocketType>(-1), ec);
    EXPECT_EQ(msg, nullptr);
    EXPECT_TRUE(ec);
}

TEST(ProtocolIOTest, ReadMessageOnClosedConnectionReturnsCleanError) {
    LoopbackPair pair;
    pair.closeB();  // FIN -> recv returns 0

    std::error_code ec;
    auto msg = Protocol::readMessage(pair.aHandle(), ec);
    EXPECT_EQ(msg, nullptr);
    EXPECT_FALSE(ec);  // Clean peer close: ec stays 0
}

TEST(ProtocolIOTest, ReadMessageOversizedLengthFails) {
    LoopbackPair pair;
    auto frame = makeFrame(SimpleMessage::MAX_MESSAGE_SIZE + 1);
    pair.writeFromB(frame.data(), frame.size());

    std::error_code ec;
    auto msg = Protocol::readMessage(pair.aHandle(), ec);
    EXPECT_EQ(msg, nullptr);
    EXPECT_TRUE(ec);
}

TEST(ProtocolIOTest, ReadMessageTruncatedPayloadByClose) {
    LoopbackPair pair;

    // Declare an 8-byte payload but send only 3 bytes before a clean close
    auto frame = makeFrame(8);
    pair.writeFromB(frame.data(), frame.size());
    pair.writeFromB(reinterpret_cast<const uint8_t*>("abc"), 3);
    pair.closeB();

    std::error_code ec;
    auto msg = Protocol::readMessage(pair.aHandle(), ec);
    EXPECT_EQ(msg, nullptr);
    EXPECT_FALSE(ec);  // Peer closed during the payload phase
}

TEST(ProtocolIOTest, ReadMessagePayloadResetError) {
    LoopbackPair pair;
    using namespace std::chrono_literals;

    // Declare an 8-byte payload but send only 4 bytes before closing with RST
    auto frame = makeFrame(8);
    pair.writeFromB(frame.data(), frame.size());
    pair.writeFromB(reinterpret_cast<const uint8_t*>("abcd"), 4);
    // Wait for data to reach the peer before triggering RST
    std::this_thread::sleep_for(100ms);
    pair.resetBWithLinger();

    std::error_code ec;
    auto msg = Protocol::readMessage(pair.aHandle(), ec);
    EXPECT_EQ(msg, nullptr);
    EXPECT_TRUE(ec);  // Connection reset during the payload phase
}
