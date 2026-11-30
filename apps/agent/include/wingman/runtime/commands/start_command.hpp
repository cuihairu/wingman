#pragma once

#include <string>

namespace wingman::runtime::commands {

struct StartOptions {
    std::string configPath = "agent.toml";
    bool forceStandalone = false;
};

/// Start the Wingman Agent service
/// @param configPath config file path
/// @return exit code
int startCommand(const std::string& configPath = "agent.toml");
int startCommand(const StartOptions& options);

} // namespace wingman::runtime::commands
