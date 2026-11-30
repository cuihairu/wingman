#pragma once

#include <string>
#include <vector>

namespace wingman::runtime::commands {

/// Run a script supported by the registered script engine
/// @param scriptPath script file path
/// @param args command-line arguments
/// @return exit code
int scriptCommand(const std::string& scriptPath, const std::vector<std::string>& args);

} // namespace wingman::runtime::commands
