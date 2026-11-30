#include "wingman/runtime/config.hpp"
#include <fstream>
#include <stdexcept>
#include <sstream>

namespace wingman::runtime {

// ========== AgentConfig implementation ==========

namespace {

std::string trim(std::string value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return "";
    }
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

std::string stripInlineComment(const std::string& line) {
    bool inQuote = false;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '"' && (i == 0 || line[i - 1] != '\\')) {
            inQuote = !inQuote;
        } else if (line[i] == '#' && !inQuote) {
            return line.substr(0, i);
        }
    }
    return line;
}

std::string unquote(std::string value) {
    value = trim(std::move(value));
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
        value = value.substr(1, value.size() - 2);
    }
    return value;
}

} // namespace

// ========== Capability and run mode derivation ==========

RunCapability AgentConfig::getCapabilities() const {
    RunCapability caps = RunCapability::None;
    if (enableRemote) {
        caps = caps | RunCapability::RemoteOutbound;
    }
    if (enableLocalIpc) {
        caps = caps | RunCapability::LocalIpc;
    }
    if (enableStandaloneScript) {
        caps = caps | RunCapability::StandaloneScript;
    }
    return caps;
}

RunMode AgentConfig::getRunMode() const {
    // Backward compatibility: derive the mode from capabilities
    auto caps = getCapabilities();

    // Hybrid: remote + local IPC enabled at the same time
    if (hasCapability(caps, RunCapability::RemoteOutbound) &&
        hasCapability(caps, RunCapability::LocalIpc)) {
        return RunMode::Hybrid;
    }

    // Remote: remote only
    if (hasCapability(caps, RunCapability::RemoteOutbound)) {
        return RunMode::Remote;
    }

    // Standalone: standalone scripts
    if (hasCapability(caps, RunCapability::StandaloneScript)) {
        return RunMode::Standalone;
    }

    // Default: unknown mode (LocalIpc only)
    return RunMode::Unknown;
}

AgentConfig AgentConfig::loadFromFile(const std::string& path) {
    std::ifstream file(path);
    if (!file) {
        throw std::runtime_error("Failed to open config file: " + path);
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    return loadFromString(buffer.str());
}

AgentConfig AgentConfig::loadFromString(const std::string& toml) {
    AgentConfig config;

    // Simple parsing (temporary implementation; should use the toml++ library)
    std::istringstream stream(toml);
    std::string line;
    std::string currentSection;  // Track current section for proper key scoping

    while (std::getline(stream, line)) {
        line = trim(stripInlineComment(line));
        if (line.empty()) continue;

        // Track section changes
        if (line[0] == '[' && line.back() == ']') {
            currentSection = line.substr(1, line.size() - 2);
            continue;
        }

        // Skip empty sections or keys if we're in a section we don't handle
        if (line[0] == '[') continue;

        // Parse key = value
        size_t pos = line.find('=');
        if (pos != std::string::npos) {
            std::string key = trim(line.substr(0, pos));
            std::string value = trim(line.substr(pos + 1));

            // Parse boolean values
            if (value == "true") {
                // Global section keys (no section prefix)
                if (currentSection.empty() || currentSection == "global") {
                    if (key == "enable_remote") config.enableRemote = true;
                    if (key == "enable_local_ipc") config.enableLocalIpc = true;
                    if (key == "enable_standalone_script") config.enableStandaloneScript = true;
                }
                // Remote section keys
                if (currentSection == "remote") {
                    if (key == "challenge_auth") config.remoteClient.useChallengeAuth = true;
                }
                // Update section keys
                if (currentSection == "update") {
                    if (key == "enabled") config.update.enabled = true;
                }
                // Debugger section keys
                if (currentSection == "debugger") {
                    if (key == "wait_for_ide") config.debugger.waitForIde = true;
                    if (key == "enable") config.debugger.enable = true;
                }
                // Logging section keys
                if (currentSection == "logging") {
                    if (key == "console") config.logging.console = true;
                }
            } else if (value == "false") {
                // Global section keys (no section prefix)
                if (currentSection.empty() || currentSection == "global") {
                    if (key == "enable_remote") config.enableRemote = false;
                    if (key == "enable_local_ipc") config.enableLocalIpc = false;
                    if (key == "enable_standalone_script") config.enableStandaloneScript = false;
                }
                // Remote section keys
                if (currentSection == "remote") {
                    if (key == "challenge_auth") config.remoteClient.useChallengeAuth = false;
                }
                // Update section keys
                if (currentSection == "update") {
                    if (key == "enabled") config.update.enabled = false;
                }
                // Debugger section keys
                if (currentSection == "debugger") {
                    if (key == "wait_for_ide") config.debugger.waitForIde = false;
                    if (key == "enable") config.debugger.enable = false;
                }
                // Logging section keys
                if (currentSection == "logging") {
                    if (key == "console") config.logging.console = false;
                }
            }
            // Parse integers
            else if (value.find_first_not_of("0123456789") == std::string::npos) {
                int intValue = std::stoi(value);
                // Remote section keys
                if (currentSection == "remote") {
                    if (key == "server_port") config.remoteClient.serverPort = intValue;
                    if (key == "reconnect_interval") config.remoteClient.reconnectInterval = intValue;
                    if (key == "max_reconnect_interval") config.remoteClient.maxReconnectInterval = intValue;
                    if (key == "heartbeat_interval") config.remoteClient.heartbeatInterval = intValue;
                    if (key == "connect_timeout") config.remoteClient.connectTimeout = intValue;
                }
                // Debugger section keys
                if (currentSection == "debugger") {
                    if (key == "listen_port") config.debugger.listenPort = intValue;
                }
                // Update section keys
                if (currentSection == "update") {
                    if (key == "poll_interval_seconds") config.update.pollIntervalSeconds = intValue;
                }
                // Performance section keys
                if (currentSection == "performance") {
                    if (key == "screenshot_cache_size") config.performance.screenshotCacheSize = intValue;
                    if (key == "match_thread_pool_size") config.performance.matchThreadPoolSize = intValue;
                    if (key == "memory_limit_mb") config.performance.memoryLimitMb = intValue;
                }
            }
            // Parse strings
            else {
                value = unquote(std::move(value));
                // Remote section keys
                if (currentSection == "remote") {
                    if (key == "server_ip") config.remoteClient.serverIp = value;
                    if (key == "register_token") config.remoteClient.registerToken = value;
                }
                // Update section keys
                if (currentSection == "update") {
                    if (key == "base_url") config.update.baseUrl = value;
                    if (key == "channel") config.update.channel = value;
                    if (key == "platform") config.update.platform = value;
                    if (key == "arch") config.update.arch = value;
                    if (key == "download_dir") config.update.downloadDir = value;
                }
                // Standalone section keys
                if (currentSection == "standalone") {
                    if (key == "script_dir") config.standalone.scriptDir = value;
                }
                // Logging section keys
                if (currentSection == "logging") {
                    if (key == "level") config.logging.level = value;
                    if (key == "file") config.logging.file = value;
                }
            }
        }
    }

    return config;
}

bool AgentConfig::saveToFile(const std::string& path) const {
    std::ofstream file(path);
    if (!file) {
        return false;
    }

    file << "# Wingman Agent configuration file\n\n";

    file << "# ========== Capabilities (combinable) ==========\n";
    file << "enable_remote = " << (enableRemote ? "true" : "false") << "\n";
    file << "enable_local_ipc = " << (enableLocalIpc ? "true" : "false") << "\n";
    file << "enable_standalone_script = " << (enableStandaloneScript ? "true" : "false") << "\n\n";

    file << "# ========== Remote mode configuration ==========\n";
    file << "[remote]\n";
    file << "server_ip = \"" << remoteClient.serverIp << "\"\n";
    file << "server_port = " << remoteClient.serverPort << "\n";
    file << "reconnect_interval = " << remoteClient.reconnectInterval << "\n";
    file << "max_reconnect_interval = " << remoteClient.maxReconnectInterval << "\n";
    file << "heartbeat_interval = " << remoteClient.heartbeatInterval << "\n";
    file << "connect_timeout = " << remoteClient.connectTimeout << "\n";
    file << "register_token = \"" << remoteClient.registerToken << "\"\n";
    file << "challenge_auth = " << (remoteClient.useChallengeAuth ? "true" : "false") << "\n\n";

    file << "# ========== Standalone mode configuration ==========\n";
    file << "[standalone]\n";
    file << "script_dir = \"" << standalone.scriptDir << "\"\n\n";

    file << "# ========== Debugger configuration ==========\n";
    file << "[debugger]\n";
    file << "enable = " << (debugger.enable ? "true" : "false") << "\n";
    file << "listen_port = " << debugger.listenPort << "\n";
    file << "wait_for_ide = " << (debugger.waitForIde ? "true" : "false") << "\n\n";

    file << "# ========== Logging configuration ==========\n";
    file << "[logging]\n";
    file << "level = \"" << logging.level << "\"\n";
    file << "file = \"" << logging.file << "\"\n";
    file << "console = " << (logging.console ? "true" : "false") << "\n\n";

    // Keep symmetric with loadFromString: loadFromString supports the three
    // [performance] integer keys; if saveToFile skipped them, user-tuned
    // performance settings would be silently wiped the first time the runtime
    // persists the config (e.g. via the Agent::applyRemoteConfig write-back path).
    file << "# ========== Performance configuration ==========\n";
    file << "[performance]\n";
    file << "screenshot_cache_size = " << performance.screenshotCacheSize << "\n";
    file << "match_thread_pool_size = " << performance.matchThreadPoolSize << "\n";
    file << "memory_limit_mb = " << performance.memoryLimitMb << "\n\n";

    // Same symmetry concern: a missing [update] section would wipe the
    // user's update pipeline settings the first time the config is persisted.
    file << "# ========== Auto-update configuration ==========\n";
    file << "[update]\n";
    file << "enabled = " << (update.enabled ? "true" : "false") << "\n";
    file << "base_url = \"" << update.baseUrl << "\"\n";
    file << "channel = \"" << update.channel << "\"\n";
    file << "platform = \"" << update.platform << "\"\n";
    file << "arch = \"" << update.arch << "\"\n";
    file << "poll_interval_seconds = " << update.pollIntervalSeconds << "\n";
    file << "download_dir = \"" << update.downloadDir << "\"\n\n";

    return file.good();
}

} // namespace wingman::runtime
