#pragma once

#include <vector>
#include <cstdint>
#include <memory>
#include <string>
#include <system_error>

#include "platform/socket_compat.hpp"

namespace wingman::transport {

/**
 * @brief Simplified message format
 *
 * With the three streams separated, each stream carries a single data type, so the protocol can be greatly simplified:
 *
 * +--------+--------+--------+--------+--------+--------+--------+--------+
 * |                    LENGTH (4 bytes, network byte order)           |
 * +--------+--------+--------+--------+--------+--------+--------+--------+
 * |                          PAYLOAD (LENGTH bytes)                   |
 * +--------+--------+--------+--------+--------+--------+--------+--------+
 *
 * That is: [4-byte length] [data]
 *
 * Why no MAGIC is needed:
 * 1. Each socket connection carries only one type of data
 * 2. The data format is negotiated when the connection is established
 * 3. TCP is reliable transport, so no extra synchronization marker is needed
 */
class SimpleMessage {
public:
    // Maximum message size (16 MiB) - consistent with Session limit for security
    static constexpr size_t MAX_MESSAGE_SIZE = 16 * 1024 * 1024;
    static constexpr size_t LENGTH_SIZE = 4;

    /**
     * @brief Create a message
     * @param payload Message payload data
     * @return The message object, or nullptr if the data is too large
     */
    static std::unique_ptr<SimpleMessage> create(const std::vector<uint8_t>& payload);

    /**
     * @brief Create a message from a string
     * @param payload Message payload string
     * @return The message object
     */
    static std::unique_ptr<SimpleMessage> create(const std::string& payload);

    /**
     * @brief Serialize the message (network byte order)
     * @return The serialized byte array
     */
    std::vector<uint8_t> serialize() const;

    /**
     * @brief Get the payload
     * @return A const reference to the payload data
     */
    const std::vector<uint8_t>& getPayload() const { return payload_; }

    /**
     * @brief Get the payload as a string
     * @return The payload data as a string
     */
    std::string getPayloadAsString() const {
        return std::string(payload_.begin(), payload_.end());
    }

    /**
     * @brief Get the payload size
     * @return The size of the payload data in bytes
     */
    size_t size() const { return payload_.size(); }

private:
    std::vector<uint8_t> payload_;

    explicit SimpleMessage(const std::vector<uint8_t>& payload);
};

/**
 * @brief Message receiver
 *
 * Handles packet fragmentation and coalescing on a TCP stream
 */
class MessageReceiver {
public:
    MessageReceiver() = default;
    ~MessageReceiver() = default;

    // Copying is disabled
    MessageReceiver(const MessageReceiver&) = delete;
    MessageReceiver& operator=(const MessageReceiver&) = delete;

    /**
     * @brief Receive data and return complete messages
     * @param data Newly received data
     * @param size Data size
     * @return A list of complete messages (may be empty)
     */
    std::vector<std::unique_ptr<SimpleMessage>> receive(const uint8_t* data, size_t size);

    /**
     * @brief Receive data (string version)
     * @param data String data
     * @return A list of complete messages
     */
    std::vector<std::unique_ptr<SimpleMessage>> receive(const std::string& data);

    /**
     * @brief Clear the buffer
     */
    void clear();

    /**
     * @brief Get the buffer size
     * @return Current number of bytes in the buffer
     */
    size_t getBufferSize() const { return buffer_.size(); }

private:
    std::vector<uint8_t> buffer_;

    /**
     * @brief Try to parse a message from the buffer
     * @return The parsed message, or nullptr if no complete message is available
     */
    std::unique_ptr<SimpleMessage> tryParseMessage();
};

/**
 * @brief Protocol helper functions
 *
 * Provides network byte order conversion and socket I/O operations
 */
namespace Protocol {

/**
 * @brief Socket type definition
 */
using SocketType = wingman::transport::SocketType;

/**
 * @brief Convert a 32-bit integer to network byte order (big-endian)
 * @param hostlong 32-bit integer in host byte order
 * @return 32-bit integer in network byte order
 */
inline uint32_t hostToNetwork32(uint32_t hostlong) {
    return ((hostlong & 0xFF) << 24) |
           ((hostlong & 0xFF00) << 8) |
           ((hostlong & 0xFF0000) >> 8) |
           ((hostlong & 0xFF000000) >> 24);
}

/**
 * @brief Convert a 32-bit integer from network byte order to host byte order
 * @param netlong 32-bit integer in network byte order
 * @return 32-bit integer in host byte order
 */
inline uint32_t networkToHost32(uint32_t netlong) {
    return ((netlong & 0xFF) << 24) |
           ((netlong & 0xFF00) << 8) |
           ((netlong & 0xFF0000) >> 8) |
           ((netlong & 0xFF000000) >> 24);
}

/**
 * @brief Write a message (send in full)
 * @param socket Socket handle
 * @param message The message to send
 * @param ec Error code (output)
 * @return true on success, false on failure
 */
bool sendMessage(SocketType socket, const SimpleMessage& message, std::error_code& ec);

/**
 * @brief Read a message (receive in full)
 * @param socket Socket handle
 * @param ec Error code (output)
 * @return The message read, or nullptr on failure
 */
std::unique_ptr<SimpleMessage> readMessage(SocketType socket, std::error_code& ec);

} // namespace Protocol

} // namespace wingman::transport
