#pragma once

#include "wingman/rpc/rpc_dispatcher.hpp"
#include "wingman/recorder.hpp"

namespace wingman::rpc {

/// Register RPC handlers for macro recording.
///
/// Methods:
///   macro.start          Start recording
///   macro.stop           Stop recording (returns the event count)
///   macro.play           Play back {speed?, repeat?}
///   macro.status         Query {recording, paused, eventCount}
///   macro.save           Save as JSON {path}
///   macro.load           Load from JSON {path}
///   macro.clear          Clear the recording
void registerMacroHandlers(RpcDispatcher& dispatcher, MacroRecorder& recorder);

} // namespace wingman::rpc
