#pragma once

#include <string>
#include <memory>
#include <vector>

// RemoteClientConfig has been moved down into libs/agentcore (shared by desktop/Android);
// it is included here to keep AgentConfig's definition complete.
#include "wingman/agentcore/remote_client_config.hpp"

namespace wingman::runtime {

// ========== Runtime capability bit flags ==========
// Capabilities are combinable rather than mutually exclusive modes
enum class RunCapability : uint32_t {
    None = 0,
    RemoteOutbound = 0x01,   // actively connect to the Go Orchestrator
    LocalIpc = 0x02,         // local IPC service (for the UI to connect to)
    StandaloneScript = 0x04, // standalone script execution
};

// Capability bitwise operators (inline to avoid ODR violations)
inline RunCapability operator|(RunCapability a, RunCapability b) {
    return static_cast<RunCapability>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

inline RunCapability operator&(RunCapability a, RunCapability b) {
    return static_cast<RunCapability>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
}

inline bool hasCapability(RunCapability capabilities, RunCapability flag) {
    return (static_cast<uint32_t>(capabilities) & static_cast<uint32_t>(flag)) != 0;
}

// ========== Run modes (backward compatible) ==========
// Legacy use; derived internally from capabilities
enum class RunMode {
    Unknown = 0,
    Remote,      // actively connect to the Go Orchestrator (legacy)
    Standalone,  // standalone mode (script only, legacy)
    Hybrid,      // hybrid mode: remote + local IPC
};

// ========== Configuration structures ==========

struct StandaloneModeConfig {
    std::string scriptDir = "./scripts";
    std::vector<std::string> autoStart;
};

struct DebuggerConfig {
    bool enable = true;
    int listenPort = 9966;
    bool waitForIde = false;
};

struct LoggingConfig {
    std::string level = "info";
    std::string file = "wingman-agent.log";
    bool console = true;
};

struct PerformanceConfig {
    int screenshotCacheSize = 10;
    int matchThreadPoolSize = 4;
    int memoryLimitMb = 512;
};

// Auto-update config ([update], ROADMAP M8.1 "runtime poll trigger" half).
// An empty baseUrl counts as disabled — when unconfigured, the poller returns a readable
// error on every poll without touching the network.
struct UpdateConfig {
    bool enabled = false;
    std::string baseUrl;              // Go server HTTP API base URL, e.g. http://192.168.1.10:9527
    std::string channel = "stable";
    std::string platform;             // empty = use the server default (windows)
    std::string arch;                 // empty = use the server default (amd64)
    int pollIntervalSeconds = 3600;   // poll interval; clamped up to 60 when < 60
    std::string downloadDir;          // directory where verified artifacts are written
};

struct AgentConfig {
    // Capability switches (combinable)
    bool enableRemote = true;      // enable the remote outbound connection
    bool enableLocalIpc = true;    // enable the local IPC server (for the UI to connect to)
    bool enableStandaloneScript = false;  // enable standalone script execution

    RemoteClientConfig remoteClient;
    StandaloneModeConfig standalone;
    DebuggerConfig debugger;
    LoggingConfig logging;
    PerformanceConfig performance;
    UpdateConfig update;

    // Load the config from a file
    static AgentConfig loadFromFile(const std::string& path);

    // Load the config from a string (TOML)
    static AgentConfig loadFromString(const std::string& toml);

    // Save to a file
    bool saveToFile(const std::string& path) const;

    // Get the capability bit flags
    RunCapability getCapabilities() const;

    // Get the effective run mode (backward compatible, derived from capabilities)
    RunMode getRunMode() const;
};

} // namespace wingman::runtime
