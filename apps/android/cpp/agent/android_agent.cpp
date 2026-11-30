#include "android_agent.hpp"

#include "agent/android_screenshot.hpp"
#include "platform/android/android_host_bridge.hpp"
#include "wingman/rpc/asset_handler.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>

namespace wingman::android {

using runtime::CommandData;
using runtime::CommandResult;
using runtime::RemoteClient;
using runtime::RemoteClientConfig;

namespace {

// The path sent down by the server looks like "scripts/hello.lua": take the basename,
// drop the extension, and use it as the scriptId for log relay (consistent with how the
// desktop presents execution_id)
std::string scriptIdFromPath(const std::string& path) {
    std::string name = path;
    const auto slash = name.find_last_of("/\\");
    if (slash != std::string::npos) {
        name = name.substr(slash + 1);
    }
    const auto dot = name.find_last_of('.');
    if (dot != std::string::npos && name.substr(dot) == ".lua") {
        name = name.substr(0, dot);
    }
    return name;
}

// dispatchViaRpcDispatcher turns a remote command into an RPC request executed through
// the shared dispatcher (same shape as the desktop apps/agent/src/agent.cpp; dispatcher
// reuse — remote agent commands reuse the same handlers registered in lib/wingman, and
// CommandData string values are parsed as JSON where possible)
CommandResult dispatchViaRpcDispatcher(rpc::RpcDispatcher& dispatcher,
                                       const std::string& command,
                                       const CommandData& data,
                                       const std::string& errorPrefix) {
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

} // namespace

AndroidAgent::AndroidAgent() = default;

AndroidAgent::~AndroidAgent() {
    stop();
}

bool AndroidAgent::start(const Config& config) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (client_ && client_->isRunning()) {
        return true;
    }

    config_ = config;

    auto rc = std::make_unique<RemoteClientConfig>();
    rc->serverIp = config.serverIp;
    rc->serverPort = config.serverPort;
    rc->useChallengeAuth = config.useChallengeAuth;

    client_ = std::make_unique<RemoteClient>(*rc);
    if (!config.agentId.empty() || !config.hostname.empty()) {
        client_->setIdentity(config.agentId, config.hostname);
    }
    nlohmann::json metadata;
    metadata["platform"] = config.platform;
    if (!config.capabilitiesJson.empty()) {
        try {
            metadata["capabilities"] = nlohmann::json::parse(config.capabilitiesJson);
        } catch (...) {
            metadata["capabilities"] = nlohmann::json::object();
        }
    }
    client_->setRegisterMetadata(metadata);
    if (!config.authToken.empty()) {
        client_->setAuthToken(config.authToken);
    }

    // Script output → agent.event "script_output" (fields match the desktop
    // standalone_mode.cpp script.output: id/output plus level; the server's handleEvent
    // persists into ExecutionLog (scriptId/message/level) and forwards to the Dashboard)
    runner_.setOutputCallback(
        [this](const std::string& line) {
            std::string scriptId;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                scriptId = activeScriptId_;
            }
            sendScriptOutput(scriptId, line, "");
        });

    // A2 capability injection: host bridge (jni_bridge registers the global before start;
    // when absent, script APIs degrade) + template image root directory
    runner_.setHostBridge(platform::android::globalHostBridge());
    runner_.setFilesDir(config.filesDir);

    // Device-side persistence for asset.sync (A3): assets such as template images land in
    // <filesDir>/assets/ (scripts reference them relatively as assets/<name> — findImage
    // resolves relative paths against filesDir, matching the desktop scriptDir/assets form)
    assetDispatcher_ = std::make_unique<rpc::RpcDispatcher>();
    rpc::registerAssetHandlers(
        *assetDispatcher_,
        (std::filesystem::path(config.filesDir) / "assets").generic_string());

    client_->setCommandCallback(
        [this](const std::string& command, const CommandData& data) {
            return onCommand(command, data);
        });

    if (!client_->start()) {
        client_.reset();
        return false;
    }
    return true;
}

void AndroidAgent::stop() {
    runner_.stop();  // sets the stop flag (idempotent); the executor thread is joined by ~ScriptRunner
    std::unique_ptr<RemoteClient> client;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        client = std::move(client_);
    }
    if (client) {
        client->stop();
    }
}

bool AndroidAgent::isRunning() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return client_ && client_->isRunning();
}

bool AndroidAgent::isConnected() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return client_ && client_->isConnected();
}

bool AndroidAgent::isScriptRunning() const {
    return runner_.isRunning();
}

std::string AndroidAgent::statusJson() const {
    std::lock_guard<std::mutex> lock(mutex_);
    nlohmann::json status = {
        {"running", client_ && client_->isRunning()},
        {"connected", client_ && client_->isConnected()},
        {"connectionState", client_ ? client_->connectionStateName() : "disconnected"},
        {"script", {
            {"running", runner_.isRunning()},
            {"executionId", runner_.executionId()},
        }},
    };
    return status.dump();
}

CommandResult AndroidAgent::onCommand(const std::string& command,
                                      const CommandData& data) {
    if (command == "run_script") {
        // Android has no server filesystem: content must be inline (§3.2)
        const auto contentIt = data.find("content");
        if (contentIt == data.end() || contentIt->second.empty()) {
            return CommandResult::error(
                "missing content: android agent cannot access server filesystem");
        }
        std::string language = "lua";
        const auto langIt = data.find("language");
        if (langIt != data.end() && !langIt->second.empty()) {
            language = langIt->second;
        }
        std::string path = "inline.lua";
        const auto pathIt = data.find("path");
        if (pathIt != data.end() && !pathIt->second.empty()) {
            path = pathIt->second;
        }
        const std::string scriptId = scriptIdFromPath(path);
        const std::string executionId = nextExecutionId();
        if (!runner_.start(executionId, contentIt->second, language)) {
            return CommandResult::error(
                "script already running or unsupported language: " + language);
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            activeScriptId_ = scriptId;
        }
        return CommandResult::ok("script started: " + executionId);

    } else if (command == "stop_script") {
        runner_.stop();
        return CommandResult::ok("stop requested");

    } else if (command == "screenshot.capture") {
        // A2: same-shape response as the desktop (JPEG q82 + base64 data URI), consumed
        // by the Go server workflow's screenshot step with zero changes; the bridge is
        // resolved at command time, tolerating the service connecting after agent start
        return handleScreenshotCapture(
            data, platform::android::globalHostBridge());

    } else if (command.rfind("asset.", 0) == 0) {
        // asset.sync: assets such as template images sent down by the server land in
        // filesDir/assets (the remote channel reuses the RPC handlers, same shape as the
        // desktop agent.cpp asset.* branch)
        if (!assetDispatcher_) {
            return CommandResult::error("asset handlers not available");
        }
        return dispatchViaRpcDispatcher(*assetDispatcher_, command, data, "asset command");

    } else if (command == "system.shutdown") {
        // Service lifecycle is owned by the Kotlin foreground service; no remote shutdown
        return CommandResult::error("system.shutdown not supported on android agent");
    }

    return CommandResult::error("command not supported: " + command);
}

void AndroidAgent::sendScriptOutput(const std::string& scriptId,
                                    const std::string& message,
                                    const std::string& level) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!client_) {
        return;
    }
    nlohmann::json payload = {
        {"scriptId", scriptId},
        {"message", message},
    };
    if (!level.empty()) {
        payload["level"] = level;
    }
    client_->sendAgentEvent("script_output", payload);
}

std::string AndroidAgent::nextExecutionId() {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(now).count();
    return "exec_" + std::to_string(seconds) + "_" + std::to_string(++executionSeq_);
}

} // namespace wingman::android
