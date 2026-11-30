#pragma once

namespace wingman::runtime {

/// Initialize crash reporting. Call after the event-log sinks are attached and
/// before command dispatch, covering all command paths and the embedded script
/// path; a no-op when built without Crashpad.
/// Failure degrades internally to no collection (a warning is logged only) and
/// does not stop the process from running.
void setupCrashReporting(const char* argv0);

} // namespace wingman::runtime
