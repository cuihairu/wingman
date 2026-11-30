#include "proxy_tunnel.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <thread>
#include <vector>

#include <asio.hpp>
#include <spdlog/spdlog.h>

namespace wingman::runtime {

// ========== base64 (self-contained: the agentcore layer must not depend on lib/wingman's crypt) ==========

namespace {

const char kBase64Chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64Encode(const std::uint8_t* data, std::size_t len) {
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 2 < len) {
        std::uint32_t v = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
        out += kBase64Chars[(v >> 18) & 0x3F];
        out += kBase64Chars[(v >> 12) & 0x3F];
        out += kBase64Chars[(v >> 6) & 0x3F];
        out += kBase64Chars[v & 0x3F];
        i += 3;
    }
    if (i + 1 == len) {
        std::uint32_t v = data[i] << 16;
        out += kBase64Chars[(v >> 18) & 0x3F];
        out += kBase64Chars[(v >> 12) & 0x3F];
        out += "==";
    } else if (i + 2 == len) {
        std::uint32_t v = (data[i] << 16) | (data[i + 1] << 8);
        out += kBase64Chars[(v >> 18) & 0x3F];
        out += kBase64Chars[(v >> 12) & 0x3F];
        out += kBase64Chars[(v >> 6) & 0x3F];
        out += "=";
    }
    return out;
}

std::optional<std::vector<std::uint8_t>> base64Decode(const std::string& in) {
    auto valueOf = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<std::uint8_t> out;
    out.reserve((in.size() / 4) * 3);
    std::uint32_t buf = 0;
    int bits = 0;
    for (char c : in) {
        if (c == '=' || c == '\n' || c == '\r') continue;
        int v = valueOf(c);
        if (v < 0) return std::nullopt;
        buf = (buf << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((buf >> bits) & 0xFF));
        }
    }
    return out;
}

// Parse a target address as "host:port" (host may be an IPv6 literal such as [::1]:22).
std::optional<std::pair<std::string, std::string>> splitTarget(const std::string& target) {
    if (!target.empty() && target.front() == '[') {
        auto close = target.find(']');
        if (close == std::string::npos || close + 1 >= target.size() || target[close + 1] != ':') {
            return std::nullopt;
        }
        return std::make_pair(target.substr(1, close - 1), target.substr(close + 2));
    }
    auto colon = target.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= target.size()) {
        return std::nullopt;
    }
    return std::make_pair(target.substr(0, colon), target.substr(colon + 1));
}

} // anonymous namespace

// ========== Connection state ==========

// Thread model: one worker thread per connection runs an io_context for the entire
// connection lifetime, and every socket operation (dial/read pump/write/close) is an
// async handler within that thread. Other threads only post work or query atomic flags
// and never touch an asio socket across threads. stop() posts teardown to each
// connection and then joins all workers — no stray threads survive object destruction
// (races between detached threads and static destruction at exit are the root problem
// this model eliminates).
//
// proxy.data may arrive before dialing completes (guacd sends its first protocol packet
// as soon as connect succeeds): writes go into the per-connection queue first and are
// flushed in order by the worker once connected — no separate dial-wait primitive.
struct ProxyTunnel::Conn : public std::enable_shared_from_this<Conn> {
    std::string proxyId;
    std::string connId;
    std::string target;

    std::shared_ptr<asio::io_context> io = std::make_shared<asio::io_context>();
    std::optional<asio::ip::tcp::socket> sock; // Created/used only on the worker thread

    std::atomic<bool> dead{false}; // Torn down; ignore duplicate teardowns and late posts

    // ---- The fields below are worker-thread-only ----
    bool connected = false;
    bool writing = false;
    std::deque<std::vector<std::uint8_t>> outQueue;
    std::vector<std::uint8_t> writeBuf; // Reused buffer for serialized writes (one in flight)
    // Dial timeout timer: teardown must be able to cancel it (otherwise stop() would
    // have to wait for the timer to expire before joining the worker). Construction/
    // destruction order relative to sock is irrelevant; it follows the Conn lifetime.
    std::optional<asio::steady_timer> deadline;

    void startRead(const std::shared_ptr<ProxyTunnel>& self);
    void queueWrite(const std::shared_ptr<ProxyTunnel>& self, std::vector<std::uint8_t> payload);
    void flushWrites(const std::shared_ptr<ProxyTunnel>& self);
    // teardown: set dead + close the socket + remove from the map + optionally send proxy.close. Idempotent.
    void teardown(const std::shared_ptr<ProxyTunnel>& self, const std::string& reason, bool notify);
};

void ProxyTunnel::Conn::teardown(const std::shared_ptr<ProxyTunnel>& self,
    const std::string& reason, bool notify) {
    if (dead.exchange(true)) {
        return;
    }
    asio::error_code ignored;
    if (deadline) {
        deadline->cancel(); // Invalidate a pending dial timer immediately; worker no longer waits the full 5s
        deadline.reset();
    }
    if (sock) {
        sock->shutdown(asio::ip::tcp::socket::shutdown_both, ignored);
        sock->close(ignored);
    }
    outQueue.clear();
    {
        std::lock_guard<std::mutex> lock(self->mu_);
        self->conns_.erase(proxyId + "/" + connId);
    }
    spdlog::info("ProxyTunnel: {} torn down ({})", connId, reason);
    if (notify) {
        self->send_("proxy.close",
            {{"proxyId", proxyId}, {"connId", connId}, {"reason", reason}});
    }
}

void ProxyTunnel::Conn::startRead(const std::shared_ptr<ProxyTunnel>& self) {
    if (dead.load() || !sock) {
        return;
    }
    auto buf = std::make_shared<std::array<std::uint8_t, 32 * 1024>>();
    sock->async_read_some(asio::buffer(*buf),
        [self, conn = shared_from_this(), buf](asio::error_code ec, std::size_t n) {
            if (conn->dead.load()) {
                return; // Caused by stop/server close: no reply
            }
            if (n > 0) {
                // Base64 encoding happens inside the handler: it copies immediately, so buffer reuse is safe
                if (!self->send_("proxy.data", {
                        {"proxyId", conn->proxyId},
                        {"connId", conn->connId},
                        {"data", base64Encode(buf->data(), n)},
                    })) {
                    // Remote link lost: the proxy stream cannot be buffered and replayed; tear down and let the server clean up
                    conn->teardown(self, "agent link lost", false);
                    return;
                }
            }
            if (ec) {
                conn->teardown(self, ec == asio::error::eof ? "target closed"
                                                            : "read error: " + ec.message(),
                    true);
                return;
            }
            conn->startRead(self); // Continue reading
        });
}

void ProxyTunnel::Conn::queueWrite(const std::shared_ptr<ProxyTunnel>& self,
    std::vector<std::uint8_t> payload) {
    if (dead.load()) {
        return;
    }
    // Always enqueue, then flush: before the dial completes flushWrites returns silently,
    // and the successful-connect handler flushes once connected — preserving order with
    // no window in which the first packet could be lost during dialing.
    outQueue.push_back(std::move(payload));
    flushWrites(self);
}

void ProxyTunnel::Conn::flushWrites(const std::shared_ptr<ProxyTunnel>& self) {
    if (dead.load() || !connected || writing || outQueue.empty() || !sock) {
        return;
    }
    writeBuf = std::move(outQueue.front());
    outQueue.pop_front();
    writing = true;
    asio::async_write(*sock, asio::buffer(writeBuf),
        [self, conn = shared_from_this()](asio::error_code ec, std::size_t) {
            conn->writing = false;
            if (conn->dead.load()) {
                return;
            }
            if (ec) {
                conn->teardown(self, "write error: " + ec.message(), true);
                return;
            }
            conn->flushWrites(self);
        });
}

// ========== Lifetime ==========

ProxyTunnel::ProxyTunnel(SendFunc send) : send_(std::move(send)) {}

ProxyTunnel::~ProxyTunnel() {
    stop();
}

void ProxyTunnel::stop() {
    std::vector<std::shared_ptr<Conn>> conns;
    std::vector<std::thread> workers;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!stopped_) {
            stopped_ = true;
            for (auto& [key, conn] : conns_) {
                conns.push_back(conn);
            }
            conns_.clear();
        }
        workers.swap(workers_); // Only one thread may collect and join
    }
    for (auto& conn : conns) {
        // All socket operations stay on the worker thread: post the teardown handler. If
        // the worker has not entered run() yet, this handler is queued first and closes the
        // connection before it is established (a later async_connect on the closed socket
        // fails immediately and follows the same teardown path).
        asio::post(*conn->io, [self = shared_from_this(), conn] {
            conn->teardown(self, "shutting down", false);
        });
    }
    for (auto& w : workers) {
        if (w.joinable()) {
            w.join();
        }
    }
    // A late handleNew with no registered worker: stopped_ is already set, so it is rejected under the lock
}

// ========== server-to-runtime commands ==========

void ProxyTunnel::handleNotify(const std::string& type, const nlohmann::json& msg) {
    if (type == "proxy.new") {
        handleNew(msg);
    } else if (type == "proxy.data") {
        handleData(msg);
    } else if (type == "proxy.close") {
        handleClose(msg);
    } else {
        spdlog::debug("ProxyTunnel: ignore notify type={}", type);
    }
}

void ProxyTunnel::handleNew(const nlohmann::json& msg) {
    std::string proxyId = msg.value("proxyId", "");
    std::string connId = msg.value("connId", "");
    std::string target = msg.value("target", "");
    if (proxyId.empty() || connId.empty() || target.empty()) {
        spdlog::warn("ProxyTunnel: proxy.new missing proxyId/connId/target");
        return;
    }

    auto conn = std::make_shared<Conn>();
    conn->proxyId = proxyId;
    conn->connId = connId;
    conn->target = target;

    {
        std::lock_guard<std::mutex> lock(mu_);
        if (stopped_) {
            // Late command after link teardown: reply with an error so the server relay tears down immediately
            send_("proxy.error", {{"proxyId", proxyId}, {"connId", connId}, {"error", "shutting down"}});
            return;
        }
        auto key = proxyId + "/" + connId;
        if (!conns_.emplace(std::move(key), conn).second) {
            spdlog::warn("ProxyTunnel: duplicate proxy.new for {}/{}", proxyId, connId);
            return;
        }
        workers_.emplace_back([self = shared_from_this(), conn] { self->runConn(conn); });
    }
}

void ProxyTunnel::handleData(const nlohmann::json& msg) {
    std::string proxyId = msg.value("proxyId", "");
    std::string connId = msg.value("connId", "");
    std::string dataB64 = msg.value("data", "");
    if (proxyId.empty() || connId.empty()) {
        return;
    }
    std::shared_ptr<Conn> conn;
    {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = conns_.find(proxyId + "/" + connId);
        if (it == conns_.end()) {
            return; // Race with proxy.close: the connection is gone; ignore silently (same idempotent semantics as cockpit)
        }
        conn = it->second;
    }
    auto data = base64Decode(dataB64);
    if (!data) {
        spdlog::warn("ProxyTunnel: proxy.data bad base64 for {}", connId);
        return;
    }
    // Decoding happens on the calling thread; enqueueing and writing are confined to the worker thread (order preserved, no cross-thread socket use)
    asio::post(*conn->io, [self = shared_from_this(), conn, payload = std::move(*data)]() mutable {
        conn->queueWrite(self, std::move(payload));
    });
}

void ProxyTunnel::handleClose(const nlohmann::json& msg) {
    std::string proxyId = msg.value("proxyId", "");
    std::string connId = msg.value("connId", "");
    if (proxyId.empty() || connId.empty()) {
        return;
    }
    std::shared_ptr<Conn> conn;
    {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = conns_.find(proxyId + "/" + connId);
        if (it == conns_.end()) {
            return;
        }
        conn = it->second;
    }
    asio::post(*conn->io, [self = shared_from_this(), conn] {
        conn->teardown(self, "server closed", false);
    });
}

// ========== worker: dial + read pump lifetime ==========

void ProxyTunnel::runConn(std::shared_ptr<Conn> conn) {
    // DNS resolution is synchronous (registry-reported addresses are usually IP literals; failures tear down immediately)
    asio::error_code resolveEc;
    asio::ip::tcp::resolver resolver(*conn->io);
    asio::ip::tcp::resolver::results_type endpoints;
    if (auto parsed = splitTarget(conn->target)) {
        endpoints = resolver.resolve(parsed->first, parsed->second, resolveEc);
    } else {
        resolveEc = asio::error::invalid_argument;
    }
    if (resolveEc || endpoints.begin() == endpoints.end()) {
        std::string err = resolveEc ? resolveEc.message() : "bad target";
        spdlog::warn("ProxyTunnel: resolve {} for {} failed: {}", conn->target, conn->connId, err);
        send_("proxy.error", {{"proxyId", conn->proxyId}, {"connId", conn->connId}, {"error", err}});
        conn->teardown(shared_from_this(), "dial failed: " + err, false);
        return;
    }

    conn->sock.emplace(*conn->io);
    conn->deadline.emplace(*conn->io);
    auto self = shared_from_this();

    // Dialing: async_connect races a 5-second timer; both handlers converge on the same
    // failure path (closing the socket from the timer makes connect call back with
    // operation_aborted). The lifetime of the settled/delay references is the runConn
    // stack frame, which encloses the io->run() execution.
    bool settled = false;
    asio::steady_timer& deadline = *conn->deadline;
    // Single-endpoint connect (in this asio version async_connect completes with
    // void(error_code); multi-address fallback is not enabled — registry-reported
    // addresses are single-host literals).
    conn->sock->async_connect(*endpoints.begin(),
        [self, conn, &settled](asio::error_code ec) {
            if (conn->dead.load()) {
                return; // Teardown happened first: the teardown owner records the failure reason
            }
            settled = true;
            if (ec) {
                std::string err = ec == asio::error::operation_aborted ? "dial timeout" : ec.message();
                spdlog::warn("ProxyTunnel: dial {} -> {} failed: {}",
                    conn->connId, conn->target, err);
                self->send_("proxy.error",
                    {{"proxyId", conn->proxyId}, {"connId", conn->connId}, {"error", err}});
                conn->teardown(self, "dial failed: " + err, false);
                return;
            }
            conn->connected = true;
            spdlog::info("ProxyTunnel: {} connected to {}", conn->connId, conn->target);
            conn->flushWrites(self);   // Flush proxy.data accumulated during dialing
            conn->startRead(self);     // Read pump: target → server
        });
    deadline.expires_after(std::chrono::seconds(5));
    deadline.async_wait([self, conn, &settled](asio::error_code) {
        if (!settled && !conn->dead.load() && conn->sock) {
            asio::error_code ignored;
            conn->sock->close(ignored); // Abort connect → its handler tears down with aborted
        }
    });

    // run() continues until the connection lifetime ends (all read/write/teardown
    // handlers complete). Every error path closes the socket via teardown and clears
    // outstanding operations, so run returns in bounded time.
    conn->io->run();

    // Backstop: when run returns, the connection has been torn down (either by a
    // handler or by stop). This only guarantees the socket resource is eventually
    // released (e.g. the window where stop tears down before sock is created).
    asio::error_code ignored;
    if (conn->sock) {
        conn->sock->close(ignored);
    }
}

} // namespace wingman::runtime
