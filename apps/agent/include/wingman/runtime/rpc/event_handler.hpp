#pragma once

#include "wingman/rpc/rpc_dispatcher.hpp"

namespace wingman::rpc {

/// Registers event-related RPC handlers (events.drain).
///
/// The GUI polls `events.drain` to fetch log/trigger/screenshot events buffered by the runtime.
void registerEventHandlers(RpcDispatcher& dispatcher);

} // namespace wingman::rpc
