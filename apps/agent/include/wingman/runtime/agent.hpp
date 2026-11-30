#pragma once

#include "wingman/runtime/config.hpp"
#include "wingman/agentcore/remote_client.hpp"
#include <memory>
#include <atomic>
#include <string>

namespace wingman::runtime {

// ========== Forward declarations ==========

class RemoteClient;
class StandaloneMode;

// ========== Agent main class ==========

class Agent {
    // P-Impl forward declaration
    class Impl;

public:
    Agent();
    ~Agent();

    // Non-copyable
    Agent(const Agent&) = delete;
    Agent& operator=(const Agent&) = delete;

    // Initialization
    bool initialize(const std::string& configPath);
    bool initialize(const AgentConfig& config);
    void shutdown();

    // Apply a new remote config (delivered over local IPC by config.setRemote):
    // update the in-memory config + write it back to the config file + hot-rebuild
    // the remote client (no runtime restart needed). After a rebuild while
    // running, it reconnects automatically; validation happens on the caller side
    // (the config handler wiring layer).
    // Returns an error string; empty string = success.
    std::string applyRemoteConfig(RemoteClientConfig next);

    // Run control
    bool start();
    void stop();
    bool isRunning() const { return running_.load(); }

    // State queries
    RunMode getMode() const;
    const AgentConfig& getConfig() const;

    // Get per-mode instances (for advanced control)
    RemoteClient* getRemoteClient();
    StandaloneMode* getStandaloneMode();

private:
    // Initialize each mode
    bool initRemoteClient();
    bool initStandaloneMode();

    // Remote command handling
    CommandResult handleRemoteCommand(const std::string& command, const CommandData& data);

    // P-Impl
    std::unique_ptr<Impl> impl_;

    // Run state
    std::atomic<bool> running_{false};
};

} // namespace wingman::runtime
