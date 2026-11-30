#pragma once

namespace wingman::runtime::commands {

/// Stop the Wingman Agent service
/// @return exit code
int stopCommand();

/// Show the Wingman Agent service status
/// @return exit code (0=running, 1=stopped)
int statusCommand();

} // namespace wingman::runtime::commands
