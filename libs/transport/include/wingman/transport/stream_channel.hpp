#pragma once

#include "wingman/transport/stream_type.hpp"
#include "wingman/transport/simple_protocol.hpp"
#include <functional>
#include <memory>
#include <system_error>
#include <string>
#include <atomic>
#include <mutex>
#include <thread>

#include "platform/socket_compat.hpp"

namespace wingman::transport {

/**
 * @brief Data receive callback
 */
using StreamDataCallback = std::function<void(const uint8_t* data, size_t size)>;

/**
 * @brief Error callback
 */
using StreamErrorCallback = std::function<void(const std::error_code& ec)>;

/**
 * @brief Stream channel state
 */
enum class StreamState : uint8_t {
    Disconnected,
    Connecting,
    Connected,
    Disconnecting,
    Error
};

/**
 * @brief Stream state string
 */
inline const char* streamStateName(StreamState state) {
    switch (state) {
        case StreamState::Disconnected:  return "Disconnected";
        case StreamState::Connecting:    return "Connecting";
        case StreamState::Connected:     return "Connected";
        case StreamState::Disconnecting: return "Disconnecting";
        case StreamState::Error:         return "Error";
        default:                         return "Unknown";
    }
}

/**
 * @brief Unidirectional stream channel
 *
 * Each stream type uses its own socket connection, optimized for that stream's characteristics.
 */
class StreamChannel {
public:
    /**
     * @brief Constructor
     * @param type Stream type
     * @param params Stream parameters
     */
    StreamChannel(StreamType type, const StreamParams& params);

    /**
     * @brief Destructor (disconnects automatically)
     */
    ~StreamChannel();

    // Copying is disabled
    StreamChannel(const StreamChannel&) = delete;
    StreamChannel& operator=(const StreamChannel&) = delete;

    /**
     * @brief Connect to a remote endpoint (client mode)
     * @param host Host address
     * @param port Port number
     * @return true on success
     */
    bool connect(const std::string& host, int port);

    /**
     * @brief Bind and listen (server mode)
     * @param host Address to bind
     * @param port Listening port
     * @return true on success
     */
    bool listen(const std::string& host, int port);

    /**
     * @brief Accept a connection (server mode)
     * @return A new stream channel; the caller owns its lifetime
     */
    std::unique_ptr<StreamChannel> accept();

    /**
     * @brief Disconnect
     */
    void disconnect();

    /**
     * @brief Send data
     * @param data Pointer to the data
     * @param size Data size
     * @return true on success
     */
    bool send(const uint8_t* data, size_t size);

    /**
     * @brief Send data (vector overload)
     */
    bool send(const std::vector<uint8_t>& data);

    /**
     * @brief Send a string message
     */
    bool send(const std::string& data);

    /**
     * @brief Start receiving data asynchronously
     * @param dataCallback Data callback
     * @param errorCallback Error callback (optional)
     */
    void startReceiving(StreamDataCallback dataCallback,
                       StreamErrorCallback errorCallback = nullptr);

    /**
     * @brief Stop receiving
     */
    void stopReceiving();

    // Getters
    StreamType getType() const { return type_; }
    StreamState getState() const { return state_.load(); }
    const std::string& getRemoteEndpoint() const { return remoteEndpoint_; }
    int getLocalPort() const { return localPort_; }
    Protocol::SocketType getSocket() const { return socket_; }
    const StreamParams& getParams() const { return params_; }

    /**
     * @brief Check whether connected
     */
    bool isConnected() const {
        return state_.load() == StreamState::Connected;
    }

    /**
     * @brief Set the data callback (used by startReceiving)
     */
    void setDataCallback(StreamDataCallback cb) { dataCallback_ = std::move(cb); }

    /**
     * @brief Set the error callback
     */
    void setErrorCallback(StreamErrorCallback cb) { errorCallback_ = std::move(cb); }

private:
    class Impl;
    std::unique_ptr<Impl> impl_;

    StreamType type_;
    StreamParams params_;
    std::atomic<StreamState> state_{StreamState::Disconnected};
    std::string remoteEndpoint_;
    int localPort_ = 0;
    Protocol::SocketType socket_ = INVALID_SOCKET_VALUE;

    StreamDataCallback dataCallback_;
    StreamErrorCallback errorCallback_;

    // Receive thread
    std::thread receiveThread_;
    std::atomic<bool> receiving_{false};

    void setState(StreamState state);
    void applySocketOptions();
    void receiveLoop();
};

/**
 * @brief Stream channel pair (bidirectional communication)
 *
 * Used by the client: a StreamChannelPair holds a request channel and a response channel
 */
class StreamChannelPair {
public:
    /**
     * @brief Constructor
     * @param requestParams Request channel parameters
     * @param responseParams Response channel parameters
     */
    StreamChannelPair(const StreamParams& requestParams,
                     const StreamParams& responseParams);

    ~StreamChannelPair() = default;

    // Copying is disabled
    StreamChannelPair(const StreamChannelPair&) = delete;
    StreamChannelPair& operator=(const StreamChannelPair&) = delete;

    /**
     * @brief Connect to the remote endpoint
     * @param host Host address
     * @param requestPort Request port
     * @param responsePort Response port
     * @return true on success
     */
    bool connect(const std::string& host, int requestPort, int responsePort);

    /**
     * @brief Disconnect all connections
     */
    void disconnect();

    /**
     * @brief Check connection status
     */
    bool isConnected() const;

    // Channel getters
    StreamChannel* getRequestChannel() { return requestChannel_.get(); }
    StreamChannel* getResponseChannel() { return responseChannel_.get(); }

private:
    std::unique_ptr<StreamChannel> requestChannel_;
    std::unique_ptr<StreamChannel> responseChannel_;
};

} // namespace wingman::transport
