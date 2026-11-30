#include <gtest/gtest.h>
#include "test_helpers.hpp"
#include "wingman/script/module_registry.hpp"
#include "wingman/script/iscript_engine.hpp"
#include <asio.hpp>
#include <thread>
#include <chrono>

using namespace wingman;
using namespace wingman::script;
using namespace wingman::script::modules;

// transport_module / inbox_module glue coverage (2026-09-22 closure).
// Both modules previously had only Windows stub branches reachable (glue body under
// WINGMAN_HAS_TRANSPORT), never touched on Linux. This file sets up real TCP listener / UDP peer
// on 127.0.0.1 and drives glue functions directly via ModuleDescriptor for end-to-end coverage.
// Cross-platform since 2026-11-08: port selection now uses an asio acceptor (the original POSIX
// socket version excluded this file from the CMake gate, so Windows CI covered neither module body).

namespace {

ModuleDescriptor getModule(const std::string& name) {
    for (auto& mod : getAllModules()) {
        if (mod.name == name) return mod;
    }
    return {};
}

const ModuleDescriptor::FunctionEntry* findFunction(const ModuleDescriptor& mod, const std::string& name) {
    for (const auto& f : mod.functions) {
        if (f.name == name) return &f;
    }
    return nullptr;
}

// Ask the kernel for a free ephemeral TCP port (bind :0, released with acceptor destruction;
// the race window is negligible in local tests)
int freeTcpPort() {
    asio::io_context io;
    asio::ip::tcp::acceptor acceptor(
        io, asio::ip::tcp::endpoint(asio::ip::address_v4::loopback(), 0));
    return static_cast<int>(acceptor.local_endpoint().port());
}

int asInt(const ScriptValue& obj, const char* key) {
    const ScriptValue* v = obj.get(key);
    return v ? static_cast<int>(v->asInt()) : -1;
}

bool asBool(const ScriptValue& obj, const char* key) {
    const ScriptValue* v = obj.get(key);
    return v ? v->asBool() : false;
}

class TransportInboxCoverageTest : public ::testing::Test {
protected:
    void SetUp() override {
        transport_ = getModule("transport");
        inbox_ = getModule("inbox");
        ASSERT_FALSE(transport_.name.empty());
        ASSERT_FALSE(inbox_.name.empty());
    }

    // Start a localhost TCP listener, returning {success,handle}
    ScriptValue listen(const std::string& id, int port) {
        const auto* fn = findFunction(transport_, "tcpListen");
        return (*fn)({ScriptValue::fromString(id), ScriptValue::fromString("127.0.0.1"),
                      ScriptValue::fromInt(port)});
    }

    ModuleDescriptor transport_;
    ModuleDescriptor inbox_;
};

// ========== TCP client/server end-to-end ==========

TEST_F(TransportInboxCoverageTest, TcpSelfConnectSendAndSessionManagement) {
    const int port = freeTcpPort();
    auto srv = listen("cov_tcp_srv", port);
    ASSERT_TRUE(asBool(srv, "success")) << "port=" << port;
    int srvHandle = asInt(srv, "handle");
    ASSERT_GT(srvHandle, 0);

    const auto* connectFn = findFunction(transport_, "tcpConnect");
    auto cli = (*connectFn)({ScriptValue::fromString("cov_cli"),
                             ScriptValue::fromString("127.0.0.1"), ScriptValue::fromInt(port)});
    ASSERT_TRUE(asBool(cli, "success"));
    int cliHandle = asInt(cli, "handle");

    const auto* isConnectedFn = findFunction(transport_, "tcpIsConnected");
    EXPECT_TRUE((*isConnectedFn)({ScriptValue::fromInt(cliHandle)}).asBool());

    const auto* sendFn = findFunction(transport_, "tcpSend");
    EXPECT_TRUE((*sendFn)({ScriptValue::fromInt(cliHandle), ScriptValue::fromString("hello-cov")}).asBool());

    // Wait for server-side accept and session registration
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    const auto* sessionsFn = findFunction(transport_, "tcpGetSessions");
    auto sessions = (*sessionsFn)({ScriptValue::fromInt(srvHandle)});
    // Server-side async accept + session registration: poll up to ~3s
    for (int i = 0; i < 30 && sessions.size() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        sessions = (*sessionsFn)({ScriptValue::fromInt(srvHandle)});
    }
    ASSERT_TRUE(sessions.isArray());
    ASSERT_GE(sessions.size(), 1u);

    const auto* broadcastFn = findFunction(transport_, "tcpBroadcast");
    EXPECT_TRUE((*broadcastFn)({ScriptValue::fromInt(srvHandle), ScriptValue::fromString("hi-all")}).asBool());

    const auto* sendToFn = findFunction(transport_, "tcpSendTo");
    int sessionId = static_cast<int>(sessions.at(0).asInt());
    EXPECT_TRUE((*sendToFn)({ScriptValue::fromInt(srvHandle),
                             ScriptValue::fromInt(sessionId), ScriptValue::fromString("hi-you")}).asBool());
    // Wait for the client-side receiving thread to dispatch messageHandler (v17 baseline: immediate
    // cleanup races the dispatch and misses callback coverage; loopback receive <1ms, 100ms is ample)
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    const auto* closeSessionFn = findFunction(transport_, "tcpCloseSession");
    EXPECT_TRUE((*closeSessionFn)({ScriptValue::fromInt(srvHandle), ScriptValue::fromInt(sessionId)}).asBool());

    const auto* disconnectFn = findFunction(transport_, "tcpDisconnect");
    EXPECT_TRUE((*disconnectFn)({ScriptValue::fromInt(cliHandle)}).asBool());

    const auto* stopFn = findFunction(transport_, "tcpStop");
    EXPECT_TRUE((*stopFn)({ScriptValue::fromInt(srvHandle)}).asBool());
    // After disconnect, isConnected takes the missing-client branch
    EXPECT_FALSE((*isConnectedFn)({ScriptValue::fromInt(cliHandle)}).asBool());
}

TEST_F(TransportInboxCoverageTest, TcpConnectRefusedReturnsErrorObject) {
    const auto* connectFn = findFunction(transport_, "tcpConnect");
    // Port 1 (tcpmux) almost certainly has no listener -> connect failure + removeClient cleanup branch
    auto result = (*connectFn)({ScriptValue::fromString("cov_refused"),
                                ScriptValue::fromString("127.0.0.1"), ScriptValue::fromInt(1)});
    EXPECT_FALSE(asBool(result, "success"));
    EXPECT_FALSE(result.get("error")->asString().empty());
}

TEST_F(TransportInboxCoverageTest, TcpListenPortConflictFails) {
    const int port = freeTcpPort();
    auto first = listen("cov_conflict_a", port);
    ASSERT_TRUE(asBool(first, "success"));

#ifdef _WIN32
    // transport_server sets reuse_address(true): Windows SO_REUSEADDR lets a second socket rebind
    // the same active port (preemption semantics), so a second listener succeeding is expected;
    // clean it up directly. On Linux a second bind of the same port always fails
    auto second = listen("cov_conflict_b", port);
    if (asBool(second, "success")) {
        const auto* stopSecond = findFunction(transport_, "tcpStop");
        (*stopSecond)({ScriptValue::fromInt(asInt(second, "handle"))});
    }
#else
    // Second listen on the same port -> listen failure + stop/removeServer cleanup branch
    auto second = listen("cov_conflict_b", port);
    EXPECT_FALSE(asBool(second, "success"));
    EXPECT_EQ(second.get("error")->asString(), "Failed to listen on port");
#endif

    // Invalid hostname fails listen identically on both platforms: real backend also reaches the
    // failure cleanup branch (this covers the Windows CI accounting without relying on SO_REUSEADDR)
    const auto* listenFn = findFunction(transport_, "tcpListen");
    auto bad = (*listenFn)({ScriptValue::fromString("cov_conflict_bad"),
                            ScriptValue::fromString("##no-such-host##"),
                            ScriptValue::fromInt(1)});
    EXPECT_FALSE(asBool(bad, "success"));

    const auto* stopFn = findFunction(transport_, "tcpStop");
    (*stopFn)({ScriptValue::fromInt(asInt(first, "handle"))});
}

TEST_F(TransportInboxCoverageTest, TcpInvalidHandleBranches) {
    const ScriptValue bogus = ScriptValue::fromInt(987654);
    const auto* sendFn = findFunction(transport_, "tcpSend");
    const auto* isConnectedFn = findFunction(transport_, "tcpIsConnected");
    const auto* sendToFn = findFunction(transport_, "tcpSendTo");
    const auto* broadcastFn = findFunction(transport_, "tcpBroadcast");
    const auto* closeSessionFn = findFunction(transport_, "tcpCloseSession");
    const auto* sessionsFn = findFunction(transport_, "tcpGetSessions");
    ASSERT_NE(sendFn, nullptr);
    ASSERT_NE(isConnectedFn, nullptr);
    ASSERT_NE(sendToFn, nullptr);
    ASSERT_NE(broadcastFn, nullptr);
    ASSERT_NE(closeSessionFn, nullptr);
    ASSERT_NE(sessionsFn, nullptr);

    EXPECT_FALSE((*sendFn)({bogus, ScriptValue::fromString("x")}).asBool());
    EXPECT_FALSE((*isConnectedFn)({bogus}).asBool());
    EXPECT_FALSE((*sendToFn)({bogus, ScriptValue::fromInt(1), ScriptValue::fromString("x")}).asBool());
    EXPECT_FALSE((*broadcastFn)({bogus, ScriptValue::fromString("x")}).asBool());
    EXPECT_FALSE((*closeSessionFn)({bogus, ScriptValue::fromInt(1)}).asBool());
    EXPECT_EQ((*sessionsFn)({bogus}).size(), 0u);
    // tcpStop returns true even for an invalid handle (idempotent remove semantics)
    const auto* stopFn = findFunction(transport_, "tcpStop");
    EXPECT_TRUE((*stopFn)({bogus}).asBool());
}

// ========== UDP round trip and error branches ==========

TEST_F(TransportInboxCoverageTest, UdpBindSendRecvRoundTrip) {
    const auto* socketFn = findFunction(transport_, "udpSocket");
    const auto* bindFn = findFunction(transport_, "udpBind");
    const auto* sendToFn = findFunction(transport_, "udpSendTo");
    const auto* recvFn = findFunction(transport_, "udpRecvFrom");
    const auto* closeFn = findFunction(transport_, "udpClose");
    ASSERT_NE(socketFn, nullptr);
    ASSERT_NE(bindFn, nullptr);
    ASSERT_NE(sendToFn, nullptr);
    ASSERT_NE(recvFn, nullptr);
    ASSERT_NE(closeFn, nullptr);

    int portA = freeTcpPort(); // UDP ports are independent of TCP; just need an unused port number here
    int portB = freeTcpPort();

    auto sockA = (*socketFn)({ScriptValue::fromString("cov_udp_a")});
    auto sockB = (*socketFn)({ScriptValue::fromString("cov_udp_b")});
    // udpSocket returns {success, handle, id}
    ASSERT_GT(asInt(sockA, "handle"), 0);
    ASSERT_GT(asInt(sockB, "handle"), 0);
    int handleA = asInt(sockA, "handle");
    int handleB = asInt(sockB, "handle");

    ASSERT_TRUE(asBool((*bindFn)({ScriptValue::fromInt(handleA), ScriptValue::fromString("127.0.0.1"),
                                  ScriptValue::fromInt(portA)}), "success"));
    ASSERT_TRUE(asBool((*bindFn)({ScriptValue::fromInt(handleB), ScriptValue::fromString("127.0.0.1"),
                                  ScriptValue::fromInt(portB)}), "success"));

    // B -> A send (kernel buffer), then A recvFrom returns immediately (receive_from has no timeout,
    // so send must come before recv or it blocks). udpSendTo returns a plain bool
    EXPECT_TRUE((*sendToFn)({ScriptValue::fromInt(handleB), ScriptValue::fromString("127.0.0.1"),
                             ScriptValue::fromInt(portA), ScriptValue::fromString("udp-payload")}).asBool());
    auto received = (*recvFn)({ScriptValue::fromInt(handleA), ScriptValue::fromInt(500)});
    // Returns {success, data}
    EXPECT_TRUE(asBool(received, "success"));
    EXPECT_EQ(received.get("data")->asString(), "udp-payload");

    EXPECT_TRUE((*closeFn)({ScriptValue::fromInt(handleA)}).asBool());
    EXPECT_TRUE((*closeFn)({ScriptValue::fromInt(handleB)}).asBool());
}

TEST_F(TransportInboxCoverageTest, UdpErrorBranches) {
    const auto* socketFn = findFunction(transport_, "udpSocket");
    const auto* bindFn = findFunction(transport_, "udpBind");
    const auto* sendToFn = findFunction(transport_, "udpSendTo");
    const auto* recvFn = findFunction(transport_, "udpRecvFrom");
    ASSERT_NE(socketFn, nullptr);
    ASSERT_NE(bindFn, nullptr);
    ASSERT_NE(sendToFn, nullptr);
    ASSERT_NE(recvFn, nullptr);

    // recvFrom on an unbound socket -> "Socket not bound" branch (returns {success:false, data:""})
    auto raw = (*socketFn)({ScriptValue::fromString("cov_udp_raw")});
    int rawHandle = asInt(raw, "handle");
    auto unbound = (*recvFn)({ScriptValue::fromInt(rawHandle), ScriptValue::fromInt(10)});
    EXPECT_FALSE(asBool(unbound, "success"));
    EXPECT_EQ(unbound.get("data")->asString(), "");

    // Invalid address bind failure
    EXPECT_FALSE(asBool((*bindFn)({ScriptValue::fromInt(rawHandle), ScriptValue::fromString("not-an-ip"),
                                   ScriptValue::fromInt(9999)}), "success"));

    // Invalid handle branch
    const ScriptValue bogus = ScriptValue::fromInt(765432);
    EXPECT_FALSE(asBool((*bindFn)({bogus, ScriptValue::fromString("127.0.0.1"), ScriptValue::fromInt(1)}), "success"));
    EXPECT_FALSE((*sendToFn)({bogus, ScriptValue::fromString("127.0.0.1"), ScriptValue::fromInt(1),
                              ScriptValue::fromString("x")}).asBool());
    // recvFrom with an invalid handle -> Invalid socket handle branch
    EXPECT_FALSE(asBool((*recvFn)({bogus}), "success"));

    // Default id branch with no args
    auto defaulted = (*socketFn)({});
    EXPECT_TRUE(asBool(defaulted, "success"));
}

TEST_F(TransportInboxCoverageTest, UdpSendToInvalidAddressFailsGracefully) {
    // Bad-address sendTo: asio::make_address throws on a non-IP string -> catch -> false
    // (complements UdpErrorBranches' bad-address bind and bad-handle sendTo; the bad-address
    // sendTo leg had never been reached before)
    const auto* socketFn = findFunction(transport_, "udpSocket");
    const auto* sendToFn = findFunction(transport_, "udpSendTo");
    ASSERT_NE(socketFn, nullptr);
    ASSERT_NE(sendToFn, nullptr);

    auto sock = (*socketFn)({ScriptValue::fromString("cov_udp_badhost")});
    ASSERT_TRUE(asBool(sock, "success"));
    const int handle = asInt(sock, "handle");

    EXPECT_FALSE((*sendToFn)({ScriptValue::fromInt(handle), ScriptValue::fromString("not-an-ip"),
                              ScriptValue::fromInt(9999), ScriptValue::fromString("x")}).asBool());
}

// ========== inbox client (lifecycle against a real TCP listener) ==========

TEST_F(TransportInboxCoverageTest, InboxLifecycleAgainstTcpListener) {
    const int port = freeTcpPort();
    auto srv = listen("cov_inbox_srv", port);
    ASSERT_TRUE(asBool(srv, "success"));

    const auto* connectFn = findFunction(inbox_, "connect");
    const auto* isConnectedFn = findFunction(inbox_, "isConnected");
    const auto* heartbeatFn = findFunction(inbox_, "heartbeat");
    const auto* consumeFn = findFunction(inbox_, "consume");
    const auto* ackFn = findFunction(inbox_, "ack");
    const auto* reportFn = findFunction(inbox_, "report");
    const auto* disconnectFn = findFunction(inbox_, "disconnect");
    ASSERT_NE(connectFn, nullptr);
    ASSERT_NE(isConnectedFn, nullptr);
    ASSERT_NE(heartbeatFn, nullptr);
    ASSERT_NE(consumeFn, nullptr);
    ASSERT_NE(ackFn, nullptr);
    ASSERT_NE(reportFn, nullptr);
    ASSERT_NE(disconnectFn, nullptr);

    auto conn = (*connectFn)({ScriptValue::fromString("tcp://127.0.0.1:" + std::to_string(port)),
                              ScriptValue::fromObject({
                                  {"agentId", ScriptValue::fromString("cov-agent")},
                                  {"heartbeatInterval", ScriptValue::fromInt(30000)},
                              })});
    ASSERT_TRUE(asBool(conn, "success")) << "port=" << port;
    int handle = asInt(conn, "handle");
    ASSERT_GT(handle, 0);

    EXPECT_TRUE((*isConnectedFn)({ScriptValue::fromInt(handle)}).asBool());
    EXPECT_TRUE((*heartbeatFn)({ScriptValue::fromInt(handle)}).asBool());

    // No messages -> consume returns null after a short timeout
    EXPECT_TRUE((*consumeFn)({ScriptValue::fromInt(handle), ScriptValue::fromInt(150)}).isNull());

    // ack/report are best-effort sent even for unknown msgId (pendingMessages_ lookup does not
    // affect the return value; local listener receives it -> send succeeds and returns true)
    EXPECT_TRUE((*ackFn)({ScriptValue::fromInt(handle), ScriptValue::fromString("no-such-msg")}).asBool());
    EXPECT_TRUE((*reportFn)({ScriptValue::fromInt(handle), ScriptValue::fromString("no-such-msg"),
                             ScriptValue::fromString("{}")}).asBool());

    EXPECT_TRUE((*disconnectFn)({ScriptValue::fromInt(handle)}).asBool());
    EXPECT_FALSE((*isConnectedFn)({ScriptValue::fromInt(handle)}).asBool());

    const auto* stopFn = findFunction(transport_, "tcpStop");
    (*stopFn)({ScriptValue::fromInt(asInt(srv, "handle"))});
}

TEST_F(TransportInboxCoverageTest, InboxErrorBranches) {
    const auto* connectFn = findFunction(inbox_, "connect");
    const auto* consumeFn = findFunction(inbox_, "consume");
    const auto* heartbeatFn = findFunction(inbox_, "heartbeat");
    const auto* isConnectedFn = findFunction(inbox_, "isConnected");
    const auto* ackFn = findFunction(inbox_, "ack");
    const auto* reportFn = findFunction(inbox_, "report");
    ASSERT_NE(connectFn, nullptr);

    // Missing URL / non-tcp scheme / connection refused
    EXPECT_FALSE(asBool((*connectFn)({}), "success"));
    EXPECT_EQ((*connectFn)({}).get("error")->asString(), "URL required");
    EXPECT_FALSE(asBool((*connectFn)({ScriptValue::fromString("http://127.0.0.1:8080")}), "success"));
    EXPECT_FALSE(asBool((*connectFn)({ScriptValue::fromString("tcp://127.0.0.1:1")}), "success"));

    // Invalid / disconnected handle branches
    const ScriptValue bogus = ScriptValue::fromInt(654321);
    EXPECT_FALSE(asBool((*consumeFn)({bogus, ScriptValue::fromInt(10)}), "success"));
    EXPECT_FALSE((*heartbeatFn)({bogus}).asBool());
    EXPECT_FALSE((*isConnectedFn)({bogus}).asBool());
    EXPECT_FALSE((*ackFn)({bogus, ScriptValue::fromString("m")}).asBool());
    EXPECT_FALSE((*reportFn)({bogus, ScriptValue::fromString("m")}).asBool());
    // Missing-args branches
    EXPECT_FALSE((*ackFn)({}).asBool());
    EXPECT_FALSE((*reportFn)({}).asBool());
    // disconnect is idempotent
    const auto* disconnectFn = findFunction(inbox_, "disconnect");
    EXPECT_TRUE((*disconnectFn)({bogus}).asBool());
}

// ========== inbox: tcp:// URL without port + report result non-JSON fallback ==========

TEST_F(TransportInboxCoverageTest, InboxUrlWithoutPortAndReportBadJsonResult) {
    const auto* connectFn = findFunction(inbox_, "connect");
    const auto* disconnectFn = findFunction(inbox_, "disconnect");
    ASSERT_NE(connectFn, nullptr);
    ASSERT_NE(disconnectFn, nullptr);

    // tcp:// without a port takes the host-parsing else branch (415-417), with the default port.
    // Whether anything listens on the default port is uncertain (connect/fail are both valid);
    // executing the parsing code is enough, just ensure no handle leaks
    auto noPort = (*connectFn)({ScriptValue::fromString("tcp://127.0.0.1"),
                                ScriptValue::fromObject({
                                    {"agentId", ScriptValue::fromString("cov-nop")},
                                    {"heartbeatInterval", ScriptValue::fromInt(30000)},
                                })});
    const int noPortHandle = asInt(noPort, "handle");
    if (noPortHandle > 0) (*disconnectFn)({ScriptValue::fromInt(noPortHandle)});

    // Third report argument is invalid JSON -> parse throws, caught -> fall back to raw string.
    // Result parsing happens before handle/client validation (534-546), no real connection needed
    const auto* reportFn = findFunction(inbox_, "report");
    ASSERT_NE(reportFn, nullptr);
    EXPECT_FALSE((*reportFn)({ScriptValue::fromInt(1), ScriptValue::fromString("m"),
                              ScriptValue::fromString("{definitely not json")}).asBool());
}

} // anonymous namespace
