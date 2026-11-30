#include "wingman/runtime/local_ipc_server.hpp"

#include "wingman/ipc/ipc_factory.hpp"
#include "wingman/platform/iscreen.hpp"
#include "wingman/platform/screen_factory.hpp"
#include "wingman/recorder.hpp"
#include "wingman/script/runtime_injections.hpp"
#include "wingman/rpc/rpc_dispatcher.hpp"
#include "wingman/rpc/script_handler.hpp"
#include "wingman/agentcore/event_buffer.hpp"
#include "wingman/runtime/notify_bridge.hpp"
#include "wingman/runtime/rpc/event_handler.hpp"
#include "wingman/runtime/rpc/macro_handler.hpp"
#include "wingman/runtime/rpc/screenshot_handler.hpp"
#include "wingman/runtime/rpc/system_handler.hpp"
#include "wingman/runtime/rpc/update_handler.hpp"
#include "wingman/rpc/trigger_handler.hpp"
#include "wingman/runtime/standalone_mode.hpp"
#include "wingman/trigger.hpp"
#include "wingman/version.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>
#include <chrono>
#include <mutex>
#include <optional>
#include <thread>

namespace wingman::runtime {

class LocalIpcServer::Impl {
public:
    StandaloneMode& standalone;
    std::string endpoint;
    std::unique_ptr<rpc::RpcDispatcher> dispatcher;
    // Null when injected externally; trigger lifetime is owned by the owner (Agent)
    TriggerManager* sharedTriggerManager = nullptr;
    std::unique_ptr<TriggerManager> triggerManager;
    std::unique_ptr<platform::IScreen> screen;
    std::unique_ptr<MacroRecorder> recorder;
    // Read/write channel for config.getRemote / config.setRemote (injected by Agent; null = GUI read-only, fails)
    std::optional<rpc::RemoteConfigAccess> remoteConfigAccess;
    // Auto-update poller (injected by Agent; null = update.* returns enabled=false)
    UpdatePoller* updatePoller = nullptr;
    std::thread serverThread;
    std::atomic<bool> stopping{false};
    std::mutex channelMutex;
    ipc::IIpcChannel* currentChannel = nullptr;

    Impl(StandaloneMode& standaloneMode, std::string endpointName, TriggerManager* shared)
        : standalone(standaloneMode), endpoint(std::move(endpointName)), sharedTriggerManager(shared) {}

    rpc::RuntimeStatusProviders statusProviders;
};

LocalIpcServer::LocalIpcServer(StandaloneMode& standalone, std::string endpoint,
    TriggerManager* sharedTriggerManager)
    : impl_(std::make_unique<Impl>(standalone, std::move(endpoint), sharedTriggerManager)) {}

void LocalIpcServer::setStatusProviders(rpc::RuntimeStatusProviders providers)
{
    impl_->statusProviders = std::move(providers);
}

void LocalIpcServer::setRemoteConfigAccess(rpc::RemoteConfigAccess access)
{
    impl_->remoteConfigAccess = std::move(access);
}

void LocalIpcServer::setUpdatePoller(UpdatePoller* poller)
{
    impl_->updatePoller = poller;
}

LocalIpcServer::~LocalIpcServer() {
    stop();
}

bool LocalIpcServer::start() {
    if (running_.load()) {
        return true;
    }

    ipc::IpcConfig config;
    config.serverName = impl_->endpoint.empty() ? ipc::IpcFactory::getDefaultEndpoint() : impl_->endpoint;

    impl_->dispatcher = std::make_unique<rpc::RpcDispatcher>();
    if (impl_->sharedTriggerManager) {
        // Reuse the externally-owned manager: the event sink is set by the owner (Agent); only RPC is registered here
        rpc::registerTriggerHandlers(*impl_->dispatcher, *impl_->sharedTriggerManager);
    } else {
        impl_->triggerManager = std::make_unique<TriggerManager>();
        // Push a trigger.fired event into the local IPC buffer when a trigger fires, so the GUI can display it in real time
        impl_->triggerManager->setOnFired([](const wingman::TriggerInstance& t) {
            wingman::runtime::EventBuffer::instance().push("trigger.fired", {
                {"id", t.id},
                {"name", t.config.name},
                {"triggered", t.triggered},
                {"lastTriggerTime", t.lastTriggerTime},
            });
        });
        rpc::registerTriggerHandlers(*impl_->dispatcher, *impl_->triggerManager);
    }
    impl_->screen = platform::createPlatformScreen();
    impl_->recorder = std::make_unique<MacroRecorder>();
    // Share the same recorder instance with the RPC macro.* handlers
    wingman::script::modules::setGlobalRecorder(impl_->recorder.get());
    rpc::registerRuntimeSystemHandlers(*impl_->dispatcher, WINGMAN_VERSION, impl_->standalone,
        impl_->statusProviders);
    rpc::registerScriptHandlers(*impl_->dispatcher, impl_->standalone);
    if (impl_->screen) {
        rpc::registerScreenshotHandlers(*impl_->dispatcher, *impl_->screen);
    } else {
        rpc::registerScreenshotHandlers(*impl_->dispatcher);
    }
    rpc::registerEventHandlers(*impl_->dispatcher);
    rpc::registerMacroHandlers(*impl_->dispatcher, *impl_->recorder);
    if (impl_->remoteConfigAccess) {
        rpc::registerRuntimeConfigHandlers(*impl_->dispatcher, *impl_->remoteConfigAccess);
    }
    // Auto-update (update.status/check/download): returns enabled=false when no poller is injected
    rpc::registerRuntimeUpdateHandlers(*impl_->dispatcher, impl_->updatePoller);
    // Script tray intents (notify.tray.*) → events.drain event stream (the GUI drives the system tray)
    installNotifyBridge();
    // Unified system event sources (systemwatch/filewatcher/trigger/macro) → events.drain
    installSystemEventBridge();

    {
        std::lock_guard<std::mutex> lock(startMutex_);
        startFailed_ = false;
    }

    auto configureChannel = [this](ipc::IIpcChannel& channel) {
        auto* channelPtr = &channel;
        channel.setMessageCallback([this, channelPtr](const ipc::IpcMessage& message) {
            nlohmann::json params = nlohmann::json::object();
            if (!message.payload.empty()) {
                try {
                    params = nlohmann::json::parse(message.payload);
                } catch (const std::exception& e) {
                    params = nlohmann::json{{"__parse_error", e.what()}};
                }
            }

            nlohmann::json responsePayload;
            if (message.type == ipc::IpcMessageType::Error) {
                responsePayload = {
                    {"type", "response"},
                    {"id", std::to_string(message.id)},
                    {"data", {{"success", false}, {"error", params.value("error", "Invalid IPC message")}}}
                };
            } else if (message.method.empty()) {
                responsePayload = {
                    {"type", "response"},
                    {"id", std::to_string(message.id)},
                    {"data", {{"success", false}, {"error", "Missing IPC method"}}}
                };
            } else if (params.contains("__parse_error")) {
                responsePayload = {
                    {"type", "response"},
                    {"id", std::to_string(message.id)},
                    {"data", {{"success", false}, {"error", "Invalid params JSON: " + params["__parse_error"].get<std::string>()}}}
                };
            } else {
                nlohmann::json request = {
                    {"type", "call"},
                    {"id", std::to_string(message.id)},
                    {"method", message.method},
                    {"params", params}
                };
                try {
                    responsePayload = nlohmann::json::parse(impl_->dispatcher->dispatch(request.dump()));
                } catch (const std::exception& e) {
                    responsePayload = {
                        {"type", "response"},
                        {"id", std::to_string(message.id)},
                        {"data", {{"success", false}, {"error", std::string("Invalid dispatcher response: ") + e.what()}}}
                    };
                }
            }

            ipc::IpcMessage response;
            response.type = ipc::IpcMessageType::Response;
            response.method = message.method;
            response.id = message.id;
            response.timestamp = static_cast<uint64_t>(
                std::chrono::steady_clock::now().time_since_epoch().count() / 1000000);
            response.payload = responsePayload.dump();

            if (!channelPtr->send(response)) {
                spdlog::warn("Failed to send local IPC response for {}", message.method);
            }
        });

        channel.setErrorCallback([](const std::string& error) {
            spdlog::warn("Local IPC error: {}", error);
        });
    };

    impl_->stopping.store(false);
    impl_->serverThread = std::thread([this, config, configureChannel]() {
        spdlog::info("Starting local IPC server on endpoint {}", config.serverName);

        while (!impl_->stopping.load()) {
            auto channel = ipc::IpcFactory::createServer(config);
            if (!channel) {
                spdlog::error("Failed to create local IPC server channel");
                {
                    std::lock_guard<std::mutex> lock(startMutex_);
                    startFailed_ = true;
                    running_.store(false);
                    startCV_.notify_one();
                }
                return;
            }

            configureChannel(*channel);

            {
                std::lock_guard<std::mutex> lock(impl_->channelMutex);
                impl_->currentChannel = channel.get();
            }

            if (!channel->connect(config.serverName)) {
                {
                    std::lock_guard<std::mutex> lock(impl_->channelMutex);
                    if (impl_->currentChannel == channel.get()) {
                        impl_->currentChannel = nullptr;
                    }
                }

                if (!impl_->stopping.load()) {
                    spdlog::error("Local IPC server failed to listen on {}", config.serverName);
                }
                {
                    std::lock_guard<std::mutex> lock(startMutex_);
                    startFailed_ = true;
                    running_.store(false);
                    startCV_.notify_one();
                }
                return;
            }

            channel->startReceiving();
            {
                std::lock_guard<std::mutex> lock(startMutex_);
                running_.store(true);
                startCV_.notify_one();
            }
            spdlog::info("Local IPC server connected on {}", config.serverName);

            // GUI client online: update the diagnostic flag and push a local event (visible to the GUI via events.drain)
            clientConnected_.store(true);
            EventBuffer::instance().push("connection.ipc_client", {
                {"state", "connected"},
                {"endpoint", config.serverName},
            });

            while (!impl_->stopping.load() && channel->isConnected()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }

            // Race closure with stop()'s currentChannel->disconnect(): both paths
            // call disconnect on the same channel, and concurrent entry would let
            // both sides join the same receiveThread (double pthread_join = UB,
            // observed as intermittent hangs). Serialize under channelMutex;
            // re-check stopping inside the lock — if the shutdown path (stop())
            // disconnects first, skip it here (channel disconnect is idempotent,
            // so duplicate calls are harmless).
            {
                std::lock_guard<std::mutex> lock(impl_->channelMutex);
                if (!impl_->stopping.load()) {
                    channel->disconnect();
                }
            }

            // GUI client offline (clean disconnect or link failure): report only when a session actually ended
            if (clientConnected_.exchange(false)) {
                EventBuffer::instance().push("connection.ipc_client", {
                    {"state", "disconnected"},
                    {"endpoint", config.serverName},
                });
                spdlog::info("Local IPC client disconnected on {}", config.serverName);
            }

            {
                std::lock_guard<std::mutex> lock(impl_->channelMutex);
                if (impl_->currentChannel == channel.get()) {
                    impl_->currentChannel = nullptr;
                }
            }
        }
    });

    // Wait for the worker thread to complete connection or fail
    {
        std::unique_lock<std::mutex> lock(startMutex_);
        startCV_.wait(lock, [this] {
            return running_.load() || startFailed_;
        });
        return running_.load() && !startFailed_;
    }
}

void LocalIpcServer::stop() {
    if (!running_.load() && !impl_->serverThread.joinable()) {
        return;
    }

    impl_->stopping.store(true);

    {
        std::lock_guard<std::mutex> lock(impl_->channelMutex);
        if (impl_->currentChannel) {
            impl_->currentChannel->disconnect();
        }
    }

    if (impl_->serverThread.joinable()) {
        impl_->serverThread.join();
    }

    impl_->dispatcher.reset();
    impl_->triggerManager.reset();
    impl_->screen.reset();
    running_.store(false);
    clientConnected_.store(false);

    // Notify any waiting threads
    {
        std::lock_guard<std::mutex> lock(startMutex_);
        startCV_.notify_all();
    }
}

} // namespace wingman::runtime
