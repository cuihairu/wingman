#include "wingman/transport/stream_channel.hpp"
#include <cstring>
#include <algorithm>
#include <cstdint>

#include "platform/socket_compat.hpp"

namespace wingman::transport {

namespace {

bool isValidPort(int port) {
    return port >= 0 && port <= 65535;
}

std::uint16_t toPortValue(int port) {
    return static_cast<std::uint16_t>(port);
}

} // namespace

// ========== StreamChannel implementation ==========

class StreamChannel::Impl {
public:
    Impl() = default;
    ~Impl() = default;
};

StreamChannel::StreamChannel(StreamType type, const StreamParams& params)
    : impl_(std::make_unique<Impl>())
    , type_(type)
    , params_(params)
    , socket_(INVALID_SOCKET_VALUE) {
}

StreamChannel::~StreamChannel() {
    disconnect();
}

bool StreamChannel::connect(const std::string& host, int port) {
    if (state_.load() != StreamState::Disconnected) {
        return false;
    }

    if (!isValidPort(port)) {
        setState(StreamState::Error);
        return false;
    }

    if (host.empty()) {
        setState(StreamState::Error);
        return false;
    }

    setState(StreamState::Connecting);

    ensureWinsock();

    // Create the socket
    socket_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket_ == INVALID_SOCKET_VALUE) {
        setState(StreamState::Error);
        return false;
    }

    // Apply socket options on a best-effort basis; a failure here does not
    // prevent the connection. Only called from connect() with a fresh, valid socket.
    applySocketOptions();

    // Connect to the server
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(toPortValue(port));

    if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) <= 0) {
        // Try to resolve the hostname
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;

        addrinfo* result = nullptr;
        if (getaddrinfo(host.c_str(), nullptr, &hints, &result) == 0) {
            // Look for a valid IPv4 entry in the result list instead of blindly
            // copying an offset from the first entry (an insufficient ai_addrlen
            // would read garbage data)
            bool resolved = false;
            for (addrinfo* ai = result; ai != nullptr; ai = ai->ai_next) {
                if (ai->ai_family == AF_INET && ai->ai_addrlen >= sizeof(sockaddr_in)) {
                    std::memcpy(&addr.sin_addr,
                                &reinterpret_cast<sockaddr_in*>(ai->ai_addr)->sin_addr,
                                sizeof(addr.sin_addr));
                    resolved = true;
                    break;
                }
            }
            freeaddrinfo(result);
            if (!resolved) {
                disconnect();
                setState(StreamState::Error);
                return false;
            }
        } else {
            disconnect();
            setState(StreamState::Error);
            return false;
        }
    }

    if (::connect(socket_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        disconnect();
        setState(StreamState::Error);
        return false;
    }

    // Get the local port
    sockaddr_in localAddr{};
    socklen_t addrLen = sizeof(localAddr);
    if (getsockname(socket_, reinterpret_cast<sockaddr*>(&localAddr), &addrLen) == 0) {
        localPort_ = ntohs(localAddr.sin_port);
    }

    remoteEndpoint_ = host + ":" + std::to_string(port);
    setState(StreamState::Connected);
    return true;
}

bool StreamChannel::listen(const std::string& host, int port) {
    if (state_.load() != StreamState::Disconnected) {
        return false;
    }

    if (!isValidPort(port)) {
        setState(StreamState::Error);
        return false;
    }

    setState(StreamState::Connecting);

    ensureWinsock();

    // Create the socket
    socket_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket_ == INVALID_SOCKET_VALUE) {
        setState(StreamState::Error);
        return false;
    }

    // Set SO_REUSEADDR
    int optval = 1;
    setsockopt(socket_, SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&optval), sizeof(optval));

    // Bind
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(toPortValue(port));

    if (!host.empty() && host != "0.0.0.0") {
        inet_pton(AF_INET, host.c_str(), &addr.sin_addr);
    }

    if (::bind(socket_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        disconnect();
        setState(StreamState::Error);
        return false;
    }

    // Listen
    if (::listen(socket_, SOMAXCONN) != 0) {
        disconnect();
        setState(StreamState::Error);
        return false;
    }

    localPort_ = port;
    setState(StreamState::Connected);  // A listening socket counts as Connected
    return true;
}

std::unique_ptr<StreamChannel> StreamChannel::accept() {
    if (state_.load() != StreamState::Connected) {
        return nullptr;
    }

    sockaddr_in clientAddr{};
    socklen_t addrLen = sizeof(clientAddr);

    Protocol::SocketType clientSocket = ::accept(
        socket_,
        reinterpret_cast<sockaddr*>(&clientAddr),
        &addrLen
    );

    if (clientSocket == INVALID_SOCKET_VALUE) {
        return nullptr;
    }

    // Create a new stream channel
    auto clientChannel = std::make_unique<StreamChannel>(type_, params_);
    clientChannel->socket_ = clientSocket;
    clientChannel->setState(StreamState::Connected);

    // Get the client information
    char clientIP[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &clientAddr.sin_addr, clientIP, sizeof(clientIP));
    clientChannel->remoteEndpoint_ = std::string(clientIP) + ":" +
                                     std::to_string(ntohs(clientAddr.sin_port));

    return clientChannel;
}

void StreamChannel::disconnect() {
    setState(StreamState::Disconnecting);

    // Close the socket first to wake up a blocked recv().
    // This must happen before stopReceiving(), otherwise recv() may block forever.
    // Note: on Linux, close() does not reliably wake a blocked recv();
    // shutdown() must be called first to trigger EOF, then close() to release the descriptor.
    if (socket_ != INVALID_SOCKET_VALUE) {
        closeSocketCompat(socket_);
        socket_ = INVALID_SOCKET_VALUE;
    }

    // Stop the receive thread (recv() now returns because the socket is closed)
    stopReceiving();

    remoteEndpoint_.clear();
    localPort_ = 0;
    setState(StreamState::Disconnected);
}

bool StreamChannel::send(const uint8_t* data, size_t size) {
    if (!isConnected()) {
        return false;
    }

    auto msg = SimpleMessage::create(std::vector<uint8_t>(data, data + size));
    if (!msg) {
        return false;
    }

    std::error_code ec;
    return Protocol::sendMessage(socket_, *msg, ec);
}

bool StreamChannel::send(const std::vector<uint8_t>& data) {
    return send(data.data(), data.size());
}

bool StreamChannel::send(const std::string& data) {
    return send(reinterpret_cast<const uint8_t*>(data.data()), data.size());
}

void StreamChannel::startReceiving(StreamDataCallback dataCallback,
                                   StreamErrorCallback errorCallback) {
    if (receiving_.load()) {
        return;  // Already receiving
    }

    dataCallback_ = std::move(dataCallback);
    errorCallback_ = std::move(errorCallback);

    receiving_.store(true);
    receiveThread_ = std::thread(&StreamChannel::receiveLoop, this);
}

void StreamChannel::stopReceiving() {
    receiving_.store(false);

    if (receiveThread_.joinable()) {
        receiveThread_.join();
    }
}

void StreamChannel::setState(StreamState state) {
    state_.store(state);
}

void StreamChannel::applySocketOptions() {
    // TCP_NODELAY
    if (params_.tcpNoDelay) {
        int flag = 1;
        setsockopt(socket_, IPPROTO_TCP, TCP_NODELAY,
                   reinterpret_cast<const char*>(&flag), sizeof(flag));
    }

    // SO_KEEPALIVE
    if (params_.keepAlive) {
        setTcpKeepAlive(socket_, params_.keepAliveIdle,
                        params_.keepAliveInterval, params_.keepAliveCount);
    }

    // SO_SNDBUF
    if (params_.sendBufferSize > 0) {
        setsockopt(socket_, SOL_SOCKET, SO_SNDBUF,
                   reinterpret_cast<const char*>(&params_.sendBufferSize), sizeof(int));
    }

    // SO_RCVBUF
    if (params_.recvBufferSize > 0) {
        setsockopt(socket_, SOL_SOCKET, SO_RCVBUF,
                   reinterpret_cast<const char*>(&params_.recvBufferSize), sizeof(int));
    }
}

void StreamChannel::receiveLoop() {
    MessageReceiver receiver;
    bool peerError = false;

    while (receiving_.load() && isConnected()) {
        uint8_t buffer[4096];
        ssize_t n = recvCompat(socket_, buffer, sizeof(buffer));
        if (n <= 0) {
            if (n < 0) {
                int error = lastSocketError();
                if (!isWouldBlock(error)) {
                    peerError = true;
                    if (errorCallback_) {
                        errorCallback_(std::error_code(error, std::system_category()));
                    }
                }
            }
            break; // <0 error, 0 connection closed
        }

        // Parse messages
        auto messages = receiver.receive(buffer, n);
        for (const auto& msg : messages) {
            if (dataCallback_) {
                dataCallback_(msg->getPayload().data(), msg->getPayload().size());
            }
        }
    }

    // Update the state when the receive loop exits due to a peer close/error
    // (rather than a local stop); otherwise isConnected() would still return
    // true after the peer disconnects. In the local disconnect() case,
    // stopReceiving() joins this thread first and disconnect() writes
    // Disconnected at the end, so there is no conflicting overwrite.
    if (receiving_.load() && state_.load() == StreamState::Connected) {
        setState(peerError ? StreamState::Error : StreamState::Disconnected);
    }

    receiving_.store(false);
}

// ========== StreamChannelPair implementation ==========

StreamChannelPair::StreamChannelPair(const StreamParams& requestParams,
                                     const StreamParams& responseParams)
    : requestChannel_(std::make_unique<StreamChannel>(
          requestParams.type, requestParams))
    , responseChannel_(std::make_unique<StreamChannel>(
          responseParams.type, responseParams)) {
}

bool StreamChannelPair::connect(const std::string& host,
                                int requestPort, int responsePort) {
    if (!requestChannel_->connect(host, requestPort)) {
        return false;
    }

    if (!responseChannel_->connect(host, responsePort)) {
        requestChannel_->disconnect();
        return false;
    }

    return true;
}

void StreamChannelPair::disconnect() {
    if (requestChannel_) {
        requestChannel_->disconnect();
    }
    if (responseChannel_) {
        responseChannel_->disconnect();
    }
}

bool StreamChannelPair::isConnected() const {
    return requestChannel_ && requestChannel_->isConnected() &&
           responseChannel_ && responseChannel_->isConnected();
}

} // namespace wingman::transport
