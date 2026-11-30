#include "wingman/runtime/rpc/config_handler.hpp"

namespace wingman::rpc {

// access is copied by value into the handler: a parameter reference dangles as
// soon as registration returns (when the caller passes a temporary object or a
// short-lived channel, capturing by reference causes a use-after-free at
// dispatch time — observed as a segfault in practice). The struct holds only
// two std::functions, so owning it by value costs nothing and matches
// system_handler's by-value capture convention for RuntimeStatusProviders.
void registerRuntimeConfigHandlers(RpcDispatcher& dispatcher,
                                   const RemoteConfigAccess& access) {
    const RemoteConfigAccess owned = access;
    dispatcher.registerHandler("config.getRemote", [owned](const nlohmann::json&) -> nlohmann::json {
        if (!owned.get) {
            return {{"success", false}, {"error", "remote config not available"}};
        }
        return {{"success", true}, {"result", owned.get()}};
    });

    dispatcher.registerHandler("config.setRemote", [owned](const nlohmann::json& req) -> nlohmann::json {
        if (!owned.apply) {
            return {{"success", false}, {"error", "remote config not writable"}};
        }
        auto error = owned.apply(req);
        if (error.empty()) {
            return {{"success", true}, {"result", owned.get()}};
        }
        return {{"success", false}, {"error", error}};
    });
}

} // namespace wingman::rpc
