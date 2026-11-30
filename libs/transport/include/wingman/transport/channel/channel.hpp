#pragma once

#include "platform/socket_compat.hpp"

#include "wingman/transport/session/session.hpp"
#include <map>
#include <mutex>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <future>

namespace wingman::transport {

// ========== Channel (message channel) ==========
// Used for multiplexing and request-response matching

// Type aliases
using ChannelId = uint64_t;

// Forward declarations
class Channel;

using ChannelPtr = std::shared_ptr<Channel>;

enum class ChannelType : uint8_t {
    RequestResponse,    // Request-response mode
    Stream,             // Streaming mode
    PubSub              // Publish-subscribe mode
};

class Channel {
    friend class ChannelManager;

public:
    Channel(ChannelId id, ChannelType type, std::weak_ptr<Session> session)
        : id_(id), type_(type), session_(session) {}

    ~Channel() {
        close();
    }

    ChannelId getId() const { return id_; }
    ChannelType getType() const { return type_; }

    // Send a request and wait for a response
    std::future<MessagePtr> request(const MessagePtr& request) {
        auto promise = std::make_shared<std::promise<MessagePtr>>();

        // Set the sequence number
        request->header.sequence = nextSequence_++;

        // Save the promise
        {
            std::lock_guard<std::mutex> lock(mutex_);
            pendingRequests_[request->header.sequence] = promise;
        }

        // Send
        if (auto session = session_.lock()) {
            session->send(request);
        } else {
            // Session is no longer valid: complete the promise immediately and remove it
            // from the pending table, so a later set_value() in close()/destructor cannot throw future_error
            std::lock_guard<std::mutex> lock(mutex_);
            pendingRequests_.erase(request->header.sequence);
            promise->set_value(nullptr);
        }

        return promise->get_future();
    }

    // Send a notification (no response required)
    void notify(const MessagePtr& message) {
        message->header.type = MessageType::Notify;

        if (auto session = session_.lock()) {
            session->send(message);
        }
    }

    // Handle a response (called by Session)
    void handleResponse(const MessagePtr& response) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto it = pendingRequests_.find(response->header.sequence);
        if (it != pendingRequests_.end()) {
            it->second->set_value(response);
            pendingRequests_.erase(it);
        }
    }

    // Close the channel
    void close() {
        std::lock_guard<std::mutex> lock(mutex_);

        // Cancel all waiting requests
        for (auto& [seq, promise] : pendingRequests_) {
            promise->set_value(nullptr);
        }
        pendingRequests_.clear();
    }

private:
    ChannelId id_;
    ChannelType type_;
    std::weak_ptr<Session> session_;
    std::mutex mutex_;
    uint32_t nextSequence_ = 1;
    std::map<uint32_t, std::shared_ptr<std::promise<MessagePtr>>> pendingRequests_;
};

// ========== Channel Manager ==========

class ChannelManager {
public:
    ChannelManager() = default;
    ~ChannelManager() {
        closeAll();
    }

    // Create a channel
    ChannelPtr createChannel(ChannelId id, ChannelType type, std::weak_ptr<Session> session) {
        std::lock_guard<std::mutex> lock(mutex_);

        auto channel = std::make_shared<Channel>(id, type, session);
        channels_[id] = channel;
        return channel;
    }

    // Get a channel
    ChannelPtr getChannel(ChannelId id) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = channels_.find(id);
        return it != channels_.end() ? it->second : nullptr;
    }

    // Close a channel
    void closeChannel(ChannelId id) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = channels_.find(id);
        if (it != channels_.end()) {
            it->second->close();
            channels_.erase(it);
        }
    }

    // Close all channels
    void closeAll() {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& [id, channel] : channels_) {
            channel->close();
        }
        channels_.clear();
    }

    // Remove all channels associated with a session
    void removeBySession(SessionId /*sessionId*/) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = channels_.begin(); it != channels_.end();) {
            if (auto session = it->second->session_.lock(); !session) {
                it = channels_.erase(it);
            } else {
                ++it;
            }
        }
    }

private:
    std::mutex mutex_;
    std::map<ChannelId, ChannelPtr> channels_;
};

} // namespace wingman::transport
