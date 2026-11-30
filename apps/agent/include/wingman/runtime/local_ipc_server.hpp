#pragma once

#include "wingman/runtime/rpc/config_handler.hpp"
#include "wingman/runtime/rpc/system_handler.hpp"
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>

namespace wingman {
class TriggerManager;
class UpdatePoller;
}

namespace wingman::runtime {

class StandaloneMode;

class LocalIpcServer {
    class Impl;

public:
    // When sharedTriggerManager is non-null, reuse an external trigger manager (e.g. the instance held by the
    // Agent, so the local IPC and remote agent channels see the same set of triggers); when null, build one and own its lifetime exclusively.
    explicit LocalIpcServer(StandaloneMode& standalone, std::string endpoint = {},
        TriggerManager* sharedTriggerManager = nullptr);
    ~LocalIpcServer();

    LocalIpcServer(const LocalIpcServer&) = delete;
    LocalIpcServer& operator=(const LocalIpcServer&) = delete;

    bool start();
    void stop();
    bool isRunning() const { return running_.load(); }

    // Whether the local IPC client (GUI) is currently connected; only meaningful after start()
    bool isClientConnected() const { return clientConnected_.load(); }

    // Inject the runtime-mode context for system.getStatus (called by the Agent before start())
    void setStatusProviders(rpc::RuntimeStatusProviders providers);

    // Inject the read/write channel for config.getRemote / config.setRemote (called by the Agent
    // before start()); when not injected, GUI requests return "not available"
    void setRemoteConfigAccess(rpc::RemoteConfigAccess access);

    // Inject the auto-update poller (called by the Agent before start()); when not injected, update.* RPCs
    // uniformly return enabled=false, and the GUI hides the update entry accordingly
    void setUpdatePoller(UpdatePoller* poller);

private:
    std::unique_ptr<Impl> impl_;
    std::atomic<bool> running_{false};
    std::atomic<bool> clientConnected_{false};
    std::mutex startMutex_;
    std::condition_variable startCV_;
    bool startFailed_ = false;
};

} // namespace wingman::runtime
