#include "wingman/runtime/rpc/update_handler.hpp"

#include "wingman/update_poller.hpp"

#include <nlohmann/json.hpp>

namespace wingman::rpc {

namespace {

// Uniform return when the update feature is not enabled: same shape as
// UpdateStatus::toJson(), so the GUI does not need to distinguish the
// "disabled" and "enabled" payload structures.
nlohmann::json disabledStatus() {
    wingman::UpdateStatus status;
    status.lastError = "update not configured";
    return status.toJson();
}

} // namespace

void registerRuntimeUpdateHandlers(RpcDispatcher& dispatcher, UpdatePoller* poller) {
    using json = nlohmann::json;

    dispatcher.registerHandler("update.status", [poller](const json&) -> json {
        if (!poller) {
            return disabledStatus();
        }
        return poller->status().toJson();
    });

    dispatcher.registerHandler("update.check", [poller](const json&) -> json {
        if (!poller) {
            return {{"started", false}, {"status", disabledStatus()}};
        }
        poller->requestCheck();
        return {{"started", true}, {"status", poller->status().toJson()}};
    });

    dispatcher.registerHandler("update.download", [poller](const json&) -> json {
        if (!poller) {
            return {{"started", false}, {"status", disabledStatus()}};
        }
        poller->requestDownload();
        return {{"started", true}, {"status", poller->status().toJson()}};
    });
}

} // namespace wingman::rpc
