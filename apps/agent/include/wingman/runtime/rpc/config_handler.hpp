#pragma once

#include "wingman/rpc/rpc_dispatcher.hpp"

#include <nlohmann/json.hpp>
#include <functional>

namespace wingman::rpc {

// RemoteConfigAccess provides the read/write channel for config.getRemote / config.setRemote.
// It is injected by the owner of LocalIpcServer (the Agent), so the handler does not depend on the Agent type:
// - get   returns the currently active remote configuration (serverIp/serverPort/registerToken/
//         challengeAuth)
// - apply applies new values (updates memory + writes the config file + hot-rebuilds the remote client)
//         and returns an error string (empty string = success)
struct RemoteConfigAccess {
    std::function<nlohmann::json()> get;
    std::function<std::string(const nlohmann::json&)> apply;
};

// Register config.getRemote / config.setRemote (local IPC only, see the architecture docs).
// The GUI reads and writes the runtime's remote registration configuration (including the A3-P1 registration token)
// through local IPC; there is no corresponding remote agent command -- remote configuration must not be rewritten
// from the Go server side.
void registerRuntimeConfigHandlers(RpcDispatcher& dispatcher,
                                   const RemoteConfigAccess& access);

} // namespace wingman::rpc
