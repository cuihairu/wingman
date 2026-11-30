#pragma once

#include "wingman/transport/stream_type.hpp"
#include "wingman/transport/stream_channel.hpp"
#include <memory>
#include <unordered_map>
#include <string>
#include <vector>
#include <mutex>

namespace wingman::transport {

/**
 * @brief Stream channel manager
 *
 * Creates, destroys, and looks up stream channels.
 */
class StreamManager {
public:
    StreamManager();
    ~StreamManager();

    // Copying is disabled
    StreamManager(const StreamManager&) = delete;
    StreamManager& operator=(const StreamManager&) = delete;

    /**
     * @brief Create a stream channel
     * @param type Stream type
     * @param name Stream name
     * @param params Stream parameters (defaults are used if empty)
     * @return Pointer to the stream channel
     */
    std::shared_ptr<StreamChannel> createStream(
        StreamType type,
        const std::string& name,
        const StreamParams& params = StreamParams()
    );

    /**
     * @brief Get a stream channel
     * @param name Stream name
     * @return Pointer to the stream channel, or nullptr if it does not exist
     */
    std::shared_ptr<StreamChannel> getStream(const std::string& name) const;

    /**
     * @brief Remove a stream channel
     * @param name Stream name
     */
    void removeStream(const std::string& name);

    /**
     * @brief Get all streams of a given type
     * @param type Stream type
     * @return List of stream channels
     */
    std::vector<std::shared_ptr<StreamChannel>> getStreamsByType(StreamType type) const;

    /**
     * @brief Disconnect all streams
     */
    void disconnectAll();

    /**
     * @brief Get the stream count
     * @return Total number of streams
     */
    size_t getStreamCount() const;

    /**
     * @brief Check whether a stream exists
     * @param name Stream name
     * @return true if it exists
     */
    bool hasStream(const std::string& name) const;

    /**
     * @brief Get all stream names
     * @return List of stream names
     */
    std::vector<std::string> getStreamNames() const;

    /**
     * @brief Clear all streams
     */
    void clear();

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::shared_ptr<StreamChannel>> streams_;

    /**
     * @brief Generate a stream name
     * @param type Stream type
     * @return The auto-generated name
     */
    std::string generateStreamName(StreamType type);

    uint32_t nextId_ = 1;
};

} // namespace wingman::transport
