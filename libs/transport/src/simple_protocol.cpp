#include "wingman/transport/simple_protocol.hpp"

#include <cstring>
#include <algorithm>


namespace wingman::transport {

// ========== SimpleMessage ==========

std::unique_ptr<SimpleMessage> SimpleMessage::create(const std::vector<uint8_t>& payload) {
    if (payload.size() > MAX_MESSAGE_SIZE) {
        return nullptr;
    }
    return std::unique_ptr<SimpleMessage>(new SimpleMessage(payload));
}

std::unique_ptr<SimpleMessage> SimpleMessage::create(const std::string& payload) {
    std::vector<uint8_t> data(payload.begin(), payload.end());
    return create(data);
}

std::vector<uint8_t> SimpleMessage::serialize() const {
    std::vector<uint8_t> result;
    result.reserve(SimpleMessage::LENGTH_SIZE + payload_.size());

    // Write the length (network byte order)
    uint32_t length = Protocol::hostToNetwork32(static_cast<uint32_t>(payload_.size()));
    const uint8_t* lengthPtr = reinterpret_cast<const uint8_t*>(&length);
    result.insert(result.end(), lengthPtr, lengthPtr + SimpleMessage::LENGTH_SIZE);

    // Write the payload
    result.insert(result.end(), payload_.begin(), payload_.end());

    return result;
}

SimpleMessage::SimpleMessage(const std::vector<uint8_t>& payload)
    : payload_(payload) {}

// ========== MessageReceiver ==========

std::vector<std::unique_ptr<SimpleMessage>> MessageReceiver::receive(
    const uint8_t* data, size_t size) {

    // Append the new data to the buffer
    buffer_.insert(buffer_.end(), data, data + size);

    std::vector<std::unique_ptr<SimpleMessage>> messages;

    // Try to parse messages
    while (auto msg = tryParseMessage()) {
        messages.push_back(std::move(msg));
    }

    return messages;
}

std::vector<std::unique_ptr<SimpleMessage>> MessageReceiver::receive(const std::string& data) {
    return receive(reinterpret_cast<const uint8_t*>(data.data()), data.size());
}

void MessageReceiver::clear() {
    buffer_.clear();
}

std::unique_ptr<SimpleMessage> MessageReceiver::tryParseMessage() {
    // Check whether there is enough data to read the length
    if (buffer_.size() < SimpleMessage::LENGTH_SIZE) {
        return nullptr;
    }

    // Read the length
    uint32_t length;
    std::memcpy(&length, buffer_.data(), SimpleMessage::LENGTH_SIZE);
    length = Protocol::networkToHost32(length);

    // Check whether the length is valid
    if (length > SimpleMessage::MAX_MESSAGE_SIZE) {
        clear();  // Discard the invalid data
        return nullptr;
    }

    // Check whether a complete message is available
    if (buffer_.size() < SimpleMessage::LENGTH_SIZE + length) {
        return nullptr;  // Incomplete data, wait for more
    }

    // Extract the payload
    std::vector<uint8_t> payload(
        buffer_.begin() + SimpleMessage::LENGTH_SIZE,
        buffer_.begin() + SimpleMessage::LENGTH_SIZE + length
    );

    // Remove the consumed data from the buffer
    buffer_.erase(
        buffer_.begin(),
        buffer_.begin() + SimpleMessage::LENGTH_SIZE + length
    );

    return SimpleMessage::create(payload);
}

// ========== Protocol ==========

bool Protocol::sendMessage(SocketType socket, const SimpleMessage& message, std::error_code& ec) {
    auto data = message.serialize();

    const uint8_t* ptr = data.data();
    size_t remaining = data.size();

    while (remaining > 0) {
        ssize_t sent = sendCompat(socket, ptr, remaining);

        if (sent <= 0) {
            if (sent < 0) {
                ec.assign(lastSocketError(), std::system_category());
            }
            return false;
        }

        ptr += sent;
        remaining -= sent;
    }

    ec.clear();
    return true;
}

std::unique_ptr<SimpleMessage> Protocol::readMessage(SocketType socket, std::error_code& ec) {
    // Read the length prefix first
    uint8_t lengthBytes[SimpleMessage::LENGTH_SIZE];
    size_t bytesRead = 0;

    while (bytesRead < SimpleMessage::LENGTH_SIZE) {
        ssize_t n = recvCompat(socket, lengthBytes + bytesRead,
                               SimpleMessage::LENGTH_SIZE - bytesRead);
        if (n < 0) {
            ec.assign(lastSocketError(), std::system_category());
            return nullptr;
        }
        if (n == 0) {
            // Connection closed
            ec.assign(0, std::system_category());
            return nullptr;
        }

        bytesRead += n;
    }

    uint32_t length;
    std::memcpy(&length, lengthBytes, SimpleMessage::LENGTH_SIZE);
    length = Protocol::networkToHost32(length);

    if (length > SimpleMessage::MAX_MESSAGE_SIZE) {
        // Payload too large, treat as an error
        ec.assign(EMSGSIZE, std::system_category());
        return nullptr;
    }

    // Read the payload
    std::vector<uint8_t> payload(length);
    bytesRead = 0;

    while (bytesRead < length) {
        ssize_t n = recvCompat(socket, payload.data() + bytesRead, length - bytesRead);
        if (n < 0) {
            ec.assign(lastSocketError(), std::system_category());
            return nullptr;
        }
        if (n == 0) {
            // Connection closed
            ec.assign(0, std::system_category());
            return nullptr;
        }

        bytesRead += n;
    }

    ec.clear();
    return SimpleMessage::create(payload);
}

} // namespace wingman::transport
