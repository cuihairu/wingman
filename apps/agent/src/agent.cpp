#include "wingman/runtime/agent.hpp"
#include "wingman/platform/app_paths.hpp"
#include "wingman/platform/screen_factory.hpp"
#include "wingman/rpc/rpc_dispatcher.hpp"
#include "wingman/rpc/asset_handler.hpp"
#include "wingman/rpc/trigger_handler.hpp"
#include "wingman/trigger.hpp"
#include "wingman/update_poller.hpp"
#include "wingman/version.hpp"
#include "wingman/window.hpp"
#include "wingman/agentcore/event_buffer.hpp"
#include "wingman/event.hpp"
#include "wingman/runtime/local_ipc_server.hpp"
#include "wingman/agentcore/remote_client.hpp"
#include "wingman/runtime/rpc/config_handler.hpp"
#include "wingman/runtime/rpc/screenshot_handler.hpp"
#include "wingman/runtime/standalone_mode.hpp"
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <chrono>
#include <filesystem>
#include <thread>
#include <vector>

namespace wingman::runtime {

namespace {

// desktopCapabilities: the desktop runtime's device capability vocabulary (ADR: Capability System).
// Aligned with the server-side KnownCapabilities (orchestrator/server/internal/agent/
// capabilities.go); declare only what this build actually implements — under-report rather
// than over-report:
//   screen.capture  ← script/screen module (capture/captureRegion/getPixel)
//   input.mouse/keyboard ← script/input module (click/move/keyDown/key/type)
//   window.enumerate/activate ← script/window module (find/activate/getForeground)
//   process.spawn  ← script/process module (start/wait/terminate)
//   vision.image/color ← script/vision module (findImage/findColor)
//   ocr            ← script/ocr module (incl. OCR_* trigger conditions)
// ml.onnx is declared only when built with WINGMAN_ENABLE_ML (default OFF uses ml_stub and
// never falsely claims inference capability); input.touch/screen.stream are not provided on
// desktop and are never declared.
std::vector<std::string> desktopCapabilities() {
    std::vector<std::string> caps = {
        "screen.capture",
        "input.mouse",
        "input.keyboard",
        "window.enumerate",
        "window.activate",
        "process.spawn",
        "vision.image",
        "vision.color",
        "ocr",
    };
#ifdef WINGMAN_ENABLE_ML
    caps.push_back("ml.onnx");
#endif
    return caps;
}

std::string scriptStateToString(ScriptState state) {
    switch (state) {
    case ScriptState::Loaded:
        return "loaded";
    case ScriptState::Running:
        return "running";
    case ScriptState::Paused:
        return "paused";
    case ScriptState::Stopped:
        return "stopped";
    case ScriptState::Error:
        return "error";
    case ScriptState::Unknown:
    default:
        return "unknown";
    }
}

// dispatchViaRpcDispatcher turns a remote command into an RPC request executed via the shared dispatcher.
// Honors the Dispatcher Reuse architectural constraint: local IPC and remote agent commands share the
// same handler set (e.g. trigger.* / screenshot.*); CommandData string values are parsed as JSON where possible.
CommandResult dispatchViaRpcDispatcher(rpc::RpcDispatcher& dispatcher, const std::string& command,
    const CommandData& data, const std::string& errorPrefix)
{
    nlohmann::json params = nlohmann::json::object();
    for (const auto& [key, value] : data) {
        try {
            params[key] = nlohmann::json::parse(value);
        } catch (const std::exception&) {
            params[key] = value;
        }
    }

    nlohmann::json request = {
        {"type", "call"},
        {"id", "remote-" + command},
        {"method", command},
        {"params", params}
    };

    try {
        auto response = nlohmann::json::parse(dispatcher.dispatch(request.dump()));
        auto payload = response.value("data", nlohmann::json::object());
        if (payload.value("success", true) == false) {
            return CommandResult::error(payload.value("error", errorPrefix + " failed"));
        }
        if (payload.contains("result")) {
            return CommandResult::okData(payload["result"].dump());
        }
        return CommandResult::okData(payload.dump());
    } catch (const std::exception& e) {
        return CommandResult::error(errorPrefix + " failed: " + e.what());
    }
}

// Arch detection: matches the default arch convention of the server-side HandleLatest (amd64 / arm64).
std::string detectArch() {
#if defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#else
    return "amd64";
#endif
}

// [update] config → poller config. Enabled only when enabled is set and base_url is non-empty;
// platform/arch are auto-detected from the local machine when unconfigured (the server's
// same-named fields can override).
UpdatePollConfig makeUpdatePollConfig(const UpdateConfig& u) {
    UpdatePollConfig cfg;
    cfg.baseUrl = (u.enabled && !u.baseUrl.empty()) ? u.baseUrl : std::string();
    cfg.channel = u.channel.empty() ? std::string("stable") : u.channel;
    cfg.platform = u.platform.empty() ? platform::platformName() : u.platform;
    cfg.arch = u.arch.empty() ? detectArch() : u.arch;
    cfg.localVersion = WINGMAN_VERSION;
    // When download_dir is unconfigured, fall back to the updates/ subdirectory under the
    // user data dir, so enabling updates does not make every download fail on a missing dir.
    cfg.downloadDir = u.downloadDir;
    if (cfg.downloadDir.empty()) {
        const auto data = platform::appDataDir();
        cfg.downloadDir = data.empty() ? std::string() : (data / "updates").string();
    }
    cfg.pollIntervalSeconds = u.pollIntervalSeconds;
    return cfg;
}

} // namespace

// ========== Agent implementation ==========

class Agent::Impl {
public:
    AgentConfig config;
    RunMode mode = RunMode::Unknown;
    // Config file path recorded by initialize(configPath); used when config.setRemote writes back.
    // Empty when constructed via initialize(AgentConfig) (nothing is written to disk, e.g. tests/embedded).
    std::string configPath;

    std::unique_ptr<RemoteClient> remoteClient;
    std::unique_ptr<StandaloneMode> standaloneMode;
    std::unique_ptr<LocalIpcServer> localIpcServer;
    // Auto-update poller ([update], outbound to the Go server; status delivered to the GUI via the event stream)
    std::unique_ptr<UpdatePoller> updatePoller;
    std::unique_ptr<rpc::RpcDispatcher> remoteDispatcher;
    std::unique_ptr<platform::IScreen> screen;
    // Shared trigger manager: local IPC and the remote agent channel see the same triggers
    std::unique_ptr<TriggerManager> triggerManager;
};

Agent::Agent() : impl_(std::make_unique<Impl>()) {}

Agent::~Agent() {
    shutdown();
}

bool Agent::initialize(const std::string& configPath) {
    impl_->configPath = configPath;
    try {
        impl_->config = AgentConfig::loadFromFile(configPath);
    } catch (const std::exception& e) {
        // Config file missing or failed to load: create the default configuration
        spdlog::warn("Failed to load config: {}, using default configuration", e.what());
        impl_->config = AgentConfig{};  // use defaults

        // Try to save the default config file
        if (impl_->config.saveToFile(configPath)) {
            spdlog::info("Created default config file: {}", configPath);
        } else {
            spdlog::warn("Failed to create default config file: {}", configPath);
        }
    }
    return initialize(impl_->config);
}

bool Agent::initialize(const AgentConfig& config) {
    impl_->config = config;
    impl_->mode = config.getRunMode();

    // Shared trigger manager: on hit, push to EventBuffer; the local IPC buffer and the remote
    // sink (registered in initRemoteClient) forward to the GUI and the Go server respectively.
    impl_->triggerManager = std::make_unique<TriggerManager>();
    impl_->triggerManager->setOnFired([](const TriggerInstance& t) {
        EventBuffer::instance().push("trigger.fired", {
            {"id", t.id},
            {"name", t.config.name},
            {"triggered", t.triggered},
            {"lastTriggerTime", t.lastTriggerTime},
        });
    });

    auto caps = config.getCapabilities();

    spdlog::info("Initializing Agent with capabilities:");
    spdlog::info("  - Remote outbound: {}",
        hasCapability(caps, RunCapability::RemoteOutbound) ? "enabled" : "disabled");
    spdlog::info("  - Local IPC: {}",
        hasCapability(caps, RunCapability::LocalIpc) ? "enabled" : "disabled");
    spdlog::info("  - Standalone script: {}",
        hasCapability(caps, RunCapability::StandaloneScript) ? "enabled" : "disabled");

    // Initialize the remote client (capability-based)
    if (hasCapability(caps, RunCapability::RemoteOutbound)) {
        if (!initRemoteClient()) {
            spdlog::error("Failed to initialize remote client");
            return false;
        }
    }

    // Initialize standalone mode (a StandaloneMode instance is needed even for local-IPC-only)
    if (hasCapability(caps, RunCapability::LocalIpc) ||
        hasCapability(caps, RunCapability::StandaloneScript)) {
        if (!initStandaloneMode()) {
            spdlog::error("Failed to initialize standalone mode");
            return false;
        }
    }

    return true;
}

void Agent::shutdown() {
    spdlog::info("Shutting down Agent");

    // Detach the remote event forwarding sink first: the lambda captures this while EventBuffer
    // is a process-wide singleton — without detaching, pushes after Agent destruction/rebuild
    // would call a dangling callback
    EventBuffer::instance().setRemoteSink(nullptr);

    // Stop the update poller first so no update.* events remain queued while the IPC service is torn down
    if (impl_->updatePoller) {
        impl_->updatePoller->stop();
        impl_->updatePoller.reset();
    }

    if (impl_->remoteClient) {
        impl_->remoteClient->stop();
        impl_->remoteClient.reset();
    }

    if (impl_->localIpcServer) {
        impl_->localIpcServer->stop();
        impl_->localIpcServer.reset();
    }

    if (impl_->standaloneMode) {
        impl_->standaloneMode->stop();
        impl_->standaloneMode.reset();
    }

    running_.store(false);
}

bool Agent::start() {
    running_.store(true);

    auto caps = impl_->config.getCapabilities();
    bool success = true;

    // Start the remote client (capability-based)
    if (impl_->remoteClient && hasCapability(caps, RunCapability::RemoteOutbound)) {
        if (!impl_->remoteClient->start()) {
            spdlog::error("Failed to start remote client");
            success = false;
        }
    }

    // Start standalone mode (when script execution is needed)
    if (impl_->standaloneMode && hasCapability(caps, RunCapability::StandaloneScript)) {
        if (!impl_->standaloneMode->start()) {
            spdlog::error("Failed to start standalone mode");
            success = false;
        }
    }

    // Start the local IPC server (capability-based; shared trigger manager, same triggers for remote/local)
    if (impl_->standaloneMode && hasCapability(caps, RunCapability::LocalIpc)) {
        impl_->localIpcServer = std::make_unique<LocalIpcServer>(
            *impl_->standaloneMode, std::string(), impl_->triggerManager.get());
        // Inject the system.getStatus context: a GUI heartbeat is enough to refresh the remote-link badge and IPC client state
        auto* ipcServer = impl_->localIpcServer.get();
        auto* remoteClient = impl_->remoteClient.get();
        impl_->localIpcServer->setStatusProviders(rpc::RuntimeStatusProviders{
            [remoteClient]() -> bool {
                return remoteClient && remoteClient->isConnected();
            },
            [remoteClient]() -> std::string {
                return remoteClient ? remoteClient->connectionStateName() : "disabled";
            },
            [ipcServer]() -> bool {
                return ipcServer && ipcServer->isClientConnected();
            },
            [mode = impl_->mode]() -> int {
                return static_cast<int>(mode);
            },
        });
        // config.getRemote / config.setRemote: the GUI reads/writes the remote registration config
        // (address + A3-P1 registration token), local IPC only, with no corresponding remote
        // command — the remote config must not be rewritten from the Go server side
        // (see docs/agent-token-auth-design.md §4.1)
        impl_->localIpcServer->setRemoteConfigAccess(rpc::RemoteConfigAccess{
            [this]() -> nlohmann::json {
                const auto& rc = impl_->config.remoteClient;
                return {
                    {"serverIp", rc.serverIp},
                    {"serverPort", rc.serverPort},
                    {"registerToken", rc.registerToken},
                    {"challengeAuth", rc.useChallengeAuth},
                };
            },
            [this](const nlohmann::json& req) -> std::string {
                const auto& cur = impl_->config.remoteClient;
                RemoteClientConfig next = cur;

                if (req.contains("serverIp")) {
                    if (!req["serverIp"].is_string() || req["serverIp"].get<std::string>().empty()) {
                        return "serverIp 必须为非空字符串";  // i18n-keep: exact-matched in tests (agent_loopback_test.cpp)
                    }
                    next.serverIp = req["serverIp"].get<std::string>();
                }
                if (req.contains("serverPort")) {
                    if (!req["serverPort"].is_number_integer()) {
                        return "serverPort 必须为整数";  // i18n-keep: exact-matched in tests (agent_loopback_test.cpp)
                    }
                    const int port = req["serverPort"].get<int>();
                    if (port < 1 || port > 65535) {
                        return "serverPort 超出范围 (1-65535)";  // i18n-keep: exact-matched in tests (agent_loopback_test.cpp)
                    }
                    next.serverPort = port;
                }
                if (req.contains("registerToken")) {
                    if (!req["registerToken"].is_string()) {
                        return "registerToken 必须为字符串";  // i18n-keep: exact-matched in tests (agent_loopback_test.cpp)
                    }
                    auto token = req["registerToken"].get<std::string>();
                    if (token.size() > 256) {
                        return "registerToken 过长（上限 256 字符）";  // i18n-keep: exact-matched in tests (agent_loopback_test.cpp)
                    }
                    next.registerToken = std::move(token);
                }
                if (req.contains("challengeAuth")) {
                    if (!req["challengeAuth"].is_boolean()) {
                        return "challengeAuth must be a boolean";
                    }
                    next.useChallengeAuth = req["challengeAuth"].get<bool>();
                }
                return applyRemoteConfig(std::move(next));
            },
        });
        // Auto-update polling ([update], ROADMAP M8.1): outbound HTTP to the Go server only,
        // no new listening ports. Status is delivered to the GUI event stream via the
        // update.status_changed event (runtime → EventBuffer → events.drain pull).
        impl_->updatePoller = std::make_unique<UpdatePoller>(makeUpdatePollConfig(impl_->config.update));
        impl_->updatePoller->setOnStateChanged([](const UpdateStatus& status) {
            EventBuffer::instance().push("update.status_changed", status.toJson());
        });
        impl_->localIpcServer->setUpdatePoller(impl_->updatePoller.get());
        if (!impl_->config.update.baseUrl.empty() && impl_->config.update.enabled) {
            impl_->updatePoller->start();
        }
        if (!impl_->localIpcServer->start()) {
            spdlog::error("Failed to start local IPC server");
            success = false;
        }
    }

    if (success) {
        spdlog::info("Agent started successfully");
    }

    return success;
}

void Agent::stop() {
    spdlog::info("Stopping Agent");
    running_.store(false);

    if (impl_->remoteClient) impl_->remoteClient->stop();
    if (impl_->updatePoller) impl_->updatePoller->stop();
    if (impl_->localIpcServer) impl_->localIpcServer->stop();
    if (impl_->standaloneMode) impl_->standaloneMode->stop();
}

std::string Agent::applyRemoteConfig(RemoteClientConfig next) {
    if (!impl_->remoteClient) {
        return "远程出站未启用，无法应用远程配置";  // i18n-keep: exact-matched in tests (agent_lifecycle_test.cpp, agent_loopback_test.cpp)
    }

    // Rebuild the remote client wholesale (serverIp/serverPort are constructor args; the token
    // must be set before start). initRemoteClient is reentrant: remoteDispatcher/screen are
    // replaced wholesale and EventBuffer::setRemoteSink is overwrite semantics — no
    // double-registration risk.
    const bool wasRunning = running_.load();
    impl_->remoteClient->stop();
    impl_->screen.reset();
    impl_->remoteClient.reset();
    impl_->remoteDispatcher.reset();

    impl_->config.remoteClient = std::move(next);
    if (!initRemoteClient()) {
        return "failed to rebuild remote client";
    }
    if (wasRunning && !impl_->remoteClient->start()) {
        // The server being temporarily unreachable is normal: keep the config (persisted below
        // as usual) and keep retrying after restart
        if (impl_->configPath.empty() || impl_->config.saveToFile(impl_->configPath)) {
            return "远程客户端已按新配置写入，但连接启动失败（将在重启后重试）";  // i18n-keep: exact-matched in tests (agent_lifecycle_test.cpp)
        }
        return "远程客户端连接启动失败，且写入配置文件失败";  // i18n-keep: exact-matched in tests (agent_lifecycle_test.cpp)
    }
    spdlog::info("Remote config applied: {}:{} (token {})",
        impl_->config.remoteClient.serverIp, impl_->config.remoteClient.serverPort,
        impl_->config.remoteClient.registerToken.empty() ? "cleared" : "set");

    // Write the config file back so the config survives a runtime restart
    if (!impl_->configPath.empty() && !impl_->config.saveToFile(impl_->configPath)) {
        return "配置已应用（本次运行生效），但写入配置文件失败";  // i18n-keep: exact-matched in tests (agent_lifecycle_test.cpp, agent_loopback_test.cpp)
    }
    return "";
}

RemoteClient* Agent::getRemoteClient() {
    return impl_->remoteClient.get();
}

StandaloneMode* Agent::getStandaloneMode() {
    return impl_->standaloneMode.get();
}

RunMode Agent::getMode() const {
    return impl_->mode;
}

const AgentConfig& Agent::getConfig() const {
    return impl_->config;
}

bool Agent::initRemoteClient() {
    impl_->remoteClient = std::make_unique<RemoteClient>(impl_->config.remoteClient);
    // Registration auth token (configured at [remote] register_token; empty = not sent,
    // see docs/agent-token-auth-design.md §4.1)
    if (!impl_->config.remoteClient.registerToken.empty()) {
        impl_->remoteClient->setAuthToken(impl_->config.remoteClient.registerToken);
    }

    // Device capability reporting (ADR: Capability System): agent.register carries the
    // platform + capabilities vocabulary; the server registers/persists/displays it (workflow
    // requires scheduling matches depend on this report). initRemoteClient is reentrant
    // (applyRemoteConfig hot-rebuild); re-inject on every rebuild.
    impl_->remoteClient->setRegisterMetadata({
        {"platform", "desktop"},
        {"capabilities", desktopCapabilities()},
    });

    impl_->remoteDispatcher = std::make_unique<rpc::RpcDispatcher>();
    impl_->screen = platform::createPlatformScreen();
    if (impl_->screen) {
        rpc::registerScreenshotHandlers(*impl_->remoteDispatcher, *impl_->screen);
    } else {
        rpc::registerScreenshotHandlers(*impl_->remoteDispatcher);
    }
    // trigger.* reuses the local IPC RPC handlers (Dispatcher Reuse)
    if (impl_->triggerManager) {
        rpc::registerTriggerHandlers(*impl_->remoteDispatcher, *impl_->triggerManager);
    }
    // asset.sync: assets such as template images are written to the assets/ subdirectory of the
    // script dir (scripts reference them relatively as assets/<name>; the response data carries
    // the absolute path on disk)
    rpc::registerAssetHandlers(*impl_->remoteDispatcher,
        (std::filesystem::path(impl_->config.standalone.scriptDir) / "assets").string());

    // Bind the command callback to handle commands issued by the server
    impl_->remoteClient->setCommandCallback([this](const std::string& command, const CommandData& data) {
        return handleRemoteCommand(command, data);
    });

    // Register remote event forwarding: when EventBuffer receives an event, selectively push it
    // to the Go server as agent.event; the server broadcasts it to the Dashboard WS
    // (listener.go handleEvent). Forward only the events the server cares about so high-frequency
    // log.line does not flood the agent uplink.
    EventBuffer::instance().setRemoteSink([this](const std::string& method, const nlohmann::json& payload) {
        if (!impl_->remoteClient) return;
        if (method == "trigger.fired") {
            impl_->remoteClient->sendAgentEvent("trigger_fired", payload);
        } else if (method == "script.state_changed") {
            impl_->remoteClient->sendAgentEvent("script_state", payload);
        } else if (method == "script.output") {
            impl_->remoteClient->sendAgentEvent("script_output", payload);
        }
        // log.line / connection.state_changed are local-only; not forwarded
    });

    // Team/inbox bridge (A4 multi-device collaboration): script wingman.team.* outbound traffic
    // goes through the EventHub team.outbound event, converted to agent-channel Notify
    // (team.join / team.leave / team.vote_* / team.status_report / team.broadcast); server-side
    // inbound inbox.message is converted to the team.inbound event and handed back to the team
    // module state machine (subscribed by team_module), acked on handling. Subscriptions are
    // deduped by name: initRemoteClient is reentrant (applyRemoteConfig hot-rebuild) and never
    // installs duplicates; the lambda reads impl_->remoteClient fresh each time, so after a
    // rebuild it still points at the current instance.
    if (!EventHub::instance().subscriptionByName("team.outbound_remote_bridge").has_value()) {
        EventHub::instance().subscribe("team.outbound", [this](const EventMessage& msg) {
            if (!impl_->remoteClient) return;
            const std::string type = msg.payload.value("type", "");
            if (type.empty()) return;
            impl_->remoteClient->sendNotify(type, msg.payload);
        }, "team.outbound_remote_bridge");
    }
    impl_->remoteClient->setNotifyHandler([this](const std::string& type, const nlohmann::json& body) {
        if (!impl_->remoteClient) return;
        if (type == "inbox.message") {
            // The sendToInbox payload carries its own type key; the HTTP team push payload does
            // not, so fill it in from messageType before handing off to the team module state
            // machine (unknown types are silently ignored)
            nlohmann::json payload = body.value("payload", nlohmann::json::object());
            if (!payload.contains("type")) {
                payload["type"] = body.value("messageType", "");
            }
            EventHub::instance().emit("team.inbound", payload);
            // Handling is acking: server GetMessages only returns un-acked messages; without
            // acking they occupy the buffer forever
            impl_->remoteClient->sendNotify("inbox.ack", {
                {"msgId", body.value("msgId", "")},
            });
        }
        // team.error / inbox.*_ack are currently log-only; no dispatching needed
    });

    return true;
}

bool Agent::initStandaloneMode() {
    impl_->standaloneMode = std::make_unique<StandaloneMode>(impl_->config.standalone);
    return true;
}

// ========== Remote command handling ==========

CommandResult Agent::handleRemoteCommand(const std::string& command, const CommandData& data) {
    spdlog::info("Received remote command: {}", command);

    if (command == "run_script") {
        // Get the script path
        auto pathIt = data.find("path");
        if (pathIt == data.end() || pathIt->second.empty()) {
            spdlog::warn("run_script missing path parameter");
            return CommandResult::error("missing path parameter");
        }

        if (!impl_->standaloneMode || !impl_->standaloneMode->isRunning()) {
            spdlog::warn("StandaloneMode not available, cannot run script");
            return CommandResult::error("StandaloneMode not available");
        }

        // Load and start the script
        std::string scriptId = impl_->standaloneMode->loadScript(pathIt->second);
        if (!scriptId.empty()) {
            if (impl_->standaloneMode->startScript(scriptId)) {
                spdlog::info("Script started: {} (path: {})", scriptId, pathIt->second);
                return CommandResult::ok("script started: " + scriptId);
            } else {
                spdlog::error("Failed to start script: {}", scriptId);
                return CommandResult::error("failed to start script: " + scriptId);
            }
        } else {
            spdlog::error("Failed to load script: {}", pathIt->second);
            return CommandResult::error("failed to load script: " + pathIt->second);
        }

    } else if (command == "system.shutdown") {
        spdlog::info("Shutting down agent due to remote command");
        // The command callback runs inline on RemoteClient's message-handling thread; a
        // synchronous stop() would join/tear down the very thread executing this callback
        // (EDEADLK) and the ack could not be sent — so reply with the ack first and hand the
        // stop off to a separate thread for the rest of the shutdown.
        // The ack is actually delivered after this callback returns (the message loop sends in
        // one place): under load the detached thread may win the race and reach RemoteClient
        // shutdown first, breaking the transport and losing the ack (root cause of the sporadic
        // timeouts when AgentLoopbackTest runs fully in parallel). Leave a grace window before
        // shutdown so the µs-scale ack delivery deterministically completes first.
        std::thread([this]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            stop();
        }).detach();
        return CommandResult::ok("agent shutting down");

    } else if (command == "list_windows") {
        nlohmann::json windows = nlohmann::json::array();
        for (const auto& info : Window::enumerate()) {
            windows.push_back({
                {"handle", static_cast<int64_t>(Window::key(info.handle))},
                {"title", info.title},
                {"isForeground", info.isForeground},
                {"bounds", {
                    {"x", info.bounds.x},
                    {"y", info.bounds.y},
                    {"width", info.bounds.width},
                    {"height", info.bounds.height}
                }}
            });
        }
        return CommandResult::okData(windows.dump());

    } else if (command == "get_status") {
        nlohmann::json scripts = nlohmann::json::array();
        if (impl_->standaloneMode) {
            for (const auto& script : impl_->standaloneMode->listScripts()) {
                scripts.push_back({
                    {"id", script.id},
                    {"path", script.path},
                    {"state", scriptStateToString(script.state)},
                    {"error", script.error},
                    {"uptime", script.uptime}
                });
            }
        }

        nlohmann::json status = {
            {"mode", static_cast<int>(impl_->mode)},
            {"remoteEnabled", impl_->config.enableRemote},
            {"localIpcEnabled", impl_->config.enableLocalIpc},
            {"standaloneScriptEnabled", impl_->config.enableStandaloneScript},
            {"standaloneRunning", impl_->standaloneMode ? impl_->standaloneMode->isRunning() : false},
            {"remoteConnected", impl_->remoteClient ? impl_->remoteClient->isConnected() : false},
            {"remoteState", impl_->remoteClient ? impl_->remoteClient->connectionStateName() : std::string("disabled")},
            {"ipcClientConnected", impl_->localIpcServer ? impl_->localIpcServer->isClientConnected() : false},
            {"scripts", scripts}
        };
        return CommandResult::okData(status.dump());

    } else if (command == "screenshot.capture") {
        if (!impl_->remoteDispatcher) {
            return CommandResult::error("remote dispatcher not available");
        }
        return dispatchViaRpcDispatcher(*impl_->remoteDispatcher, command, data, "screenshot capture");

    } else if (command.rfind("trigger.", 0) == 0) {
        // trigger.list / toggle / add / remove / update: the remote channel reuses the local IPC
        // RPC handlers (Dispatcher Reuse); the Dashboard accesses them transparently via the Go server.
        if (!impl_->remoteDispatcher || !impl_->triggerManager) {
            return CommandResult::error("trigger handlers not available");
        }
        return dispatchViaRpcDispatcher(*impl_->remoteDispatcher, command, data, "trigger command");

    } else if (command.rfind("asset.", 0) == 0) {
        // asset.sync: the remote channel reuses the RPC handler (Dispatcher Reuse)
        if (!impl_->remoteDispatcher) {
            return CommandResult::error("asset handlers not available");
        }
        return dispatchViaRpcDispatcher(*impl_->remoteDispatcher, command, data, "asset command");

    } else if (command == "stop_script") {
        auto scriptIdIt = data.find("script_id");
        if (scriptIdIt != data.end() && !scriptIdIt->second.empty()) {
            if (impl_->standaloneMode) {
                if (impl_->standaloneMode->stopScript(scriptIdIt->second)) {
                    spdlog::info("Script stopped: {}", scriptIdIt->second);
                    return CommandResult::ok("script stopped: " + scriptIdIt->second);
                } else {
                    spdlog::error("Failed to stop script: {}", scriptIdIt->second);
                    return CommandResult::error("failed to stop script: " + scriptIdIt->second);
                }
            } else {
                return CommandResult::error("StandaloneMode not available");
            }
        }
        return CommandResult::error("missing script_id parameter");
    } else {
        spdlog::warn("Unknown remote command: {}", command);
        return CommandResult::error("unknown command: " + command);
    }
}

} // namespace wingman::runtime
