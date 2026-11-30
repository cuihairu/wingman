#pragma once

namespace wingman::runtime::commands {

/// Deliberately triggers a null-pointer crash to verify the crash capture pipeline
/// (dump written to disk + symbolized recovery).
/// In builds with capture enabled the process is guaranteed to exit abnormally;
/// this function does not return.
int crashTestCommand();

} // namespace wingman::runtime::commands
