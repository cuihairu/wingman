#pragma once

#include <cstdint>
#include <string>

namespace wingman::transport {

/**
 * @brief Stream type
 *
 * Three-stream separation: each stream uses its own socket connection
 */
enum class StreamType : uint8_t {
    CONTROL = 0,    // Control stream - commands, responses, configuration
    SCREEN  = 1,    // Screen stream - screenshots, frame data
    EVENT   = 2,    // Event stream - triggers, notifications, logs
};

/**
 * @brief Get the stream type name
 */
inline const char* streamTypeName(StreamType type) {
    switch (type) {
        case StreamType::CONTROL: return "CONTROL";
        case StreamType::SCREEN:  return "SCREEN";
        case StreamType::EVENT:   return "EVENT";
        default:                 return "UNKNOWN";
    }
}

/**
 * @brief Stream parameter configuration
 *
 * Socket parameters optimized for different stream types
 */
struct StreamParams {
    StreamType type;

    // Socket options
    bool tcpNoDelay = false;      // Disable Nagle's algorithm (low latency)
    bool tcpCork = false;         // Batch transmission (high throughput)
    bool keepAlive = false;       // Keep the connection alive
    int sendBufferSize = 0;       // Send buffer size (bytes)
    int recvBufferSize = 0;       // Receive buffer size (bytes)
    int keepAliveIdle = 0;        // Keep-alive idle time (seconds)
    int keepAliveInterval = 0;    // Keep-alive interval (seconds)
    int keepAliveCount = 0;       // Keep-alive retry count

    // Stream configuration
    size_t maxMessageSize = 0;    // Maximum message size (bytes)
    int timeoutMs = 0;            // Operation timeout (milliseconds)

    /**
     * @brief Get the default configuration
     */
    static StreamParams getDefault(StreamType type) {
        switch (type) {
            case StreamType::CONTROL:
                // Control stream: low latency first
                return {
                    .type = type,
                    .tcpNoDelay = true,           // Disable Nagle, send immediately
                    .keepAlive = true,
                    .keepAliveIdle = 30,
                    .keepAliveInterval = 5,
                    .keepAliveCount = 3,
                    .maxMessageSize = 1 * 1024 * 1024,  // 1MB
                    .timeoutMs = 5000
                };

            case StreamType::SCREEN:
                // Screen stream: high throughput first
                return {
                    .type = type,
                    .tcpCork = true,              // Batch transmission
                    .sendBufferSize = 256 * 1024,  // 256KB
                    .recvBufferSize = 256 * 1024,
                    .maxMessageSize = 16 * 1024 * 1024,  // 16MB
                    .timeoutMs = 10000
                };

            case StreamType::EVENT:
                // Event stream: low frequency, keep-alive
                return {
                    .type = type,
                    .tcpNoDelay = true,
                    .keepAlive = true,
                    .keepAliveIdle = 60,
                    .keepAliveInterval = 10,
                    .keepAliveCount = 3,
                    .maxMessageSize = 256 * 1024,  // 256KB
                    .timeoutMs = 3000
                };
        }
        return {};
    }
};

} // namespace wingman::transport
