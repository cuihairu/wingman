#pragma once

// ProxyTunnel data plane: the server sends proxy.* Notify frames and the runtime
// branches into raw TCP dialing (ported from the agent-side implementation paired with
// cockpit's guac_relay on 2026-10-02). Purpose: Guacamole target forwarding — guacd
// dials the server's loopback relay, bytes flow over the agent link to here, and the
// runtime dials the target from its own network position (host semantics: an address
// reachable from the agent side).
//
// Architectural constraint (CLAUDE.md): the runtime must not introduce a listening
// surface — this class only dials, never listens. All socket operations are confined
// to a per-connection worker thread's io_context (async model); server-to-runtime
// writes are posted into that same thread via a per-connection queue, avoiding mixed
// cross-thread sync/async socket usage.
//
// Lifetime semantics: connections do not survive a remote link disconnect. proxy.data
// is not queued in the outbox (replaying stale data would corrupt the protocol session).
// When the link closes, stop() tears down all connections; the server-side relay tears
// down its session along with its own session closure.

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

namespace wingman::runtime {

class ProxyTunnel : public std::enable_shared_from_this<ProxyTunnel> {
public:
    // SendFunc sends Notify frames in the runtime-to-server direction. Returning false
    // means the remote link is unavailable (not connected / write failed), and the
    // caller then tears down the corresponding connection — a proxy stream cannot be
    // buffered and replayed, so a dead link means a dead session.
    using SendFunc =
        std::function<bool(const std::string& msgType, const nlohmann::json& fields)>;

    explicit ProxyTunnel(SendFunc send);
    ~ProxyTunnel();

    ProxyTunnel(const ProxyTunnel&) = delete;
    ProxyTunnel& operator=(const ProxyTunnel&) = delete;

    // handleNotify processes proxy.new / proxy.data / proxy.close frames from the
    // server (routed here by RemoteClient::handleNotifyMessage based on the type
    // prefix). proxy.error travels runtime-to-server, so any received one is ignored.
    void handleNotify(const std::string& type, const nlohmann::json& msg);

    // stop tears down all connections (idempotent). Called by RemoteClient::stop() when closing the remote link.
    void stop();

private:
    struct Conn;

    void handleNew(const nlohmann::json& msg);
    void handleData(const nlohmann::json& msg);
    void handleClose(const nlohmann::json& msg);
    void runConn(std::shared_ptr<Conn> conn);

    SendFunc send_;

    std::mutex mu_;
    std::map<std::string, std::shared_ptr<Conn>> conns_; // key: proxyId + "/" + connId
    std::vector<std::thread> workers_;                   // Connection workers (all joined by stop)
    bool stopped_ = false;
};

} // namespace wingman::runtime
