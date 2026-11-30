#pragma once

#include "wingman/runtime/config.hpp"
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace wingman::runtime {

// ========== Script states ==========

enum class ScriptState {
    Unknown,
    Loaded,
    Running,
    Paused,
    Stopped,
    Error
};

struct ScriptInfo {
    std::string id;
    std::string path;
    ScriptState state = ScriptState::Unknown;
    std::string error;
    int64_t uptime = 0;
};

// ========== Standalone mode ==========

class StandaloneMode {
    class Impl;

public:
public:
    StandaloneMode(const StandaloneModeConfig& config);
    ~StandaloneMode();

    // Start/stop
    bool start();
    void stop();
    bool isRunning() const { return running_.load(); }

    // Script management
    std::string loadScript(const std::string& path);
    bool unloadScript(const std::string& id);
    bool startScript(const std::string& id);
    bool pauseScript(const std::string& id);
    bool resumeScript(const std::string& id);
    bool stopScript(const std::string& id);
    size_t pauseAllScripts();
    size_t resumeAllScripts();
    size_t stopAllScripts();

    // Queries
    std::vector<ScriptInfo> listScripts() const;
    ScriptInfo getScript(const std::string& id) const;

    // Get configuration
    const StandaloneModeConfig& getConfig() const;

private:
    // Generate a script ID
    std::string generateScriptId();
    // P-Impl
    std::unique_ptr<Impl> impl_;
    std::atomic<bool> running_{false};
};

} // namespace wingman::runtime
