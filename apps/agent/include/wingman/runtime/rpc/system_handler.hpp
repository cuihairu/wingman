#pragma once

#include "wingman/rpc/rpc_dispatcher.hpp"
#include <functional>
#include <string>

namespace wingman::runtime {
class StandaloneMode;
}

namespace wingman::rpc {

// RuntimeStatusProviders supplies run-mode context for system.getStatus.
// Injected by the owner of LocalIpcServer (the Agent) so the handler does not
// depend on the Agent type directly; when not injected, each field falls back
// to "disabled/unknown", preserving backward compatibility.
struct RuntimeStatusProviders {
    std::function<bool()> remoteConnected;
    std::function<std::string()> remoteStateName;
    std::function<bool()> ipcClientConnected;
    std::function<int()> runMode;
};

void registerRuntimeSystemHandlers(RpcDispatcher& dispatcher,
                                   const std::string& version,
                                   runtime::StandaloneMode& standalone,
                                   const RuntimeStatusProviders& providers = {});

} // namespace wingman::rpc
