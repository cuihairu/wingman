#pragma once

#include "wingman/rpc/rpc_dispatcher.hpp"

namespace wingman {
class UpdatePoller;
}

namespace wingman::rpc {

// Register update.status / update.check / update.download (local IPC only;
// see the architecture decision: the GUI controls the runtime only through local IPC, and the runtime only connects
// outbound to the Go server).
//
// A null poller means the update feature is disabled ([update] not configured or turned off); all three methods return
// a readable status with enabled=false, so the GUI hides the update entry instead of reporting an error.
//
// check/download are both triggered asynchronously: the actual work runs on the poller's worker thread (HTTP can at
// worst wait for a transfer timeout and must not block the local IPC handler thread), and the result is posted back
// to the GUI via the update.status_changed event (runtime -> EventBuffer -> fetched by events.drain).
void registerRuntimeUpdateHandlers(RpcDispatcher& dispatcher, UpdatePoller* poller);

} // namespace wingman::rpc
