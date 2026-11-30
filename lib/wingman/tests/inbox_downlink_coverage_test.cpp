#include <gtest/gtest.h>
#include "test_helpers.hpp"
#include "wingman/script/module_registry.hpp"
#include "wingman/script/iscript_engine.hpp"
#include "wingman/crypt.hpp"
#include <asio.hpp>
#include <thread>
#include <chrono>

using namespace wingman;
using namespace wingman::script;
using namespace wingman::script::modules;

// inbox downlink coverage test (2026-09-23 coverage batch 7): inbox_module previously only had uplink
// lifecycle coverage (transport_inbox_coverage_test); the server -> client direction -- the whole
// handleMessage/handleInboxMessage message-handling chain, consume dequeue and payload
// five-type conversion, pending-full / missing-msgId defenses, connect reuse -- had zero coverage.
// This file starts a server with the transport glue tcpListen and pushes JSON frames via tcpSendTo to a registered session
// to drive the client receive thread, exercising the downlink end to end.
// Since 2026-11-08 the file compiles cross-platform: port selection now uses an asio acceptor (the earlier POSIX socket version
// kept this file excluded by the CMake gate, so the Windows CI coverage scope missed the downlink main body).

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

ScriptValue call(const ModuleDescriptor& mod, const std::string& name,
                 std::vector<ScriptValue> args = {}) {
    const auto* fn = findFunction(mod, name);
    EXPECT_NE(fn, nullptr) << "missing function: " << name;
    if (!fn) return ScriptValue::null();
    return (*fn)(std::move(args));
}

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

bool waitUntil(const std::function<bool()>& pred, int timeoutMs = 3000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return pred();
}

class InboxDownlinkCoverageTest : public ::testing::Test {
protected:
    void SetUp() override {
        transport_ = getModule("transport");
        inbox_ = getModule("inbox");
        ASSERT_FALSE(transport_.name.empty());
        ASSERT_FALSE(inbox_.name.empty());

        port_ = freeTcpPort();
        auto srv = call(transport_, "tcpListen", {ScriptValue::fromString("wg7_srv"),
                                                  ScriptValue::fromString("127.0.0.1"),
                                                  ScriptValue::fromInt(port_)});
        ASSERT_TRUE(asBool(srv, "success")) << "port=" << port_;
        srvHandle_ = asInt(srv, "handle");
    }

    void TearDown() override {
        if (srvHandle_ > 0) {
            call(transport_, "tcpStop", {ScriptValue::fromInt(srvHandle_)});
        }
        call(inbox_, "disconnect"); // idempotent cleanup of the default client
    }

    // After the client connects, poll for the server-side session id
    int64_t waitForSession() {
        int64_t sessionId = -1;
        waitUntil([&] {
            const auto sessions = call(transport_, "tcpGetSessions", {ScriptValue::fromInt(srvHandle_)});
            if (sessions.isArray() && !sessions.arrayVal.empty()) {
                sessionId = sessions.arrayVal[0].asInt();
                return true;
            }
            return false;
        });
        return sessionId;
    }

    // server -> client pushes one JSON text frame (frame framing is done by the transport layer)
    bool push(const std::string& body) {
        const int64_t sessionId = waitForSession();
        if (sessionId < 0) return false;
        return call(transport_, "tcpSendTo", {ScriptValue::fromInt(srvHandle_),
                                              ScriptValue::fromInt(sessionId),
                                              ScriptValue::fromString(body)}).asBool();
    }

    ScriptValue connectInbox(int heartbeatMs, int maxPending) {
        return call(inbox_, "connect", {ScriptValue::fromString("tcp://127.0.0.1:" + std::to_string(port_)),
                                        ScriptValue::fromObject({
                                            {"agentId", ScriptValue::fromString("wg7-agent")},
                                            {"heartbeatInterval", ScriptValue::fromInt(heartbeatMs)},
                                            {"maxPendingMessages", ScriptValue::fromInt(maxPending)},
                                        })});
    }

    ModuleDescriptor transport_;
    ModuleDescriptor inbox_;
    int port_ = 0;
    int srvHandle_ = -1;
};

// ========== Downlink full drive: handleMessage three types + bad JSON + enqueue/defense + consume five-type conversion ==========

TEST_F(InboxDownlinkCoverageTest, DownlinkChainAndConsumePayloadTypes) {
    auto conn = connectInbox(40, 1); // 40ms heartbeat drives heartbeatLoop; maxPending=1 drives the cap rejection
    ASSERT_TRUE(asBool(conn, "success")) << "port=" << port_;
    const int handle = asInt(conn, "handle");
    ASSERT_GT(handle, 0);
    EXPECT_TRUE(call(inbox_, "isConnected", {ScriptValue::fromInt(handle)}).asBool());
    ASSERT_TRUE(waitUntil([&] { return waitForSession() >= 0; })) << "server never saw the session";

    // Three downlink control frame types + bad JSON (handleMessage dispatch/exception branches)
    EXPECT_TRUE(push(R"({"type":"inbox.register_ack"})"));
    EXPECT_TRUE(push(R"({"type":"inbox.heartbeat_ack"})"));
    EXPECT_TRUE(push(R"({"type":"inbox.some_unknown"})"));
    EXPECT_TRUE(push("not-json{{{"));

    // inbox.message + object payload -> enqueue (InboxMessage four-arg ctor + push + empty callback skip)
    ASSERT_TRUE(push(R"({"type":"inbox.message","msgId":"m1","messageType":"task",)"
                     R"("payload":{"k":"v"},"timestamp":1234})"));

    // consume retrieval: object payload conversion (kv value is the dump string)
    ScriptValue got;
    ASSERT_TRUE(waitUntil([&] {
        got = call(inbox_, "consume", {ScriptValue::fromInt(handle), ScriptValue::fromInt(50)});
        return !got.isNull();
    })) << "m1 never arrived";
    EXPECT_EQ(got.get("msgId")->asString(), "m1");
    EXPECT_EQ(got.get("type")->asString(), "task");
    EXPECT_EQ(got.get("payload")->get("k")->asString(), "\"v\"");
    EXPECT_EQ(got.get("timestamp")->asInt(), 1234);

    // ack hits pending (marks acked, best-effort uplink)
    EXPECT_TRUE(call(inbox_, "ack", {ScriptValue::fromInt(handle),
                                     ScriptValue::fromString("m1")}).asBool());

    // pending full (m1 stays in pending after consume, maxPending=1) -> the second is rejected, not enqueued.
    // push only guarantees writing to the server->client link; when the client IO thread processes it is asynchronous:
    // wait 300ms first to let the frame settle (loopback round-trip measured <5ms, window has two orders of magnitude of slack),
    // then assert the rejection, and only then report to release pending -- avoiding a race with report.
    ASSERT_TRUE(push(R"({"type":"inbox.message","msgId":"m2","payload":"dropped"})"));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    EXPECT_TRUE(call(inbox_, "consume", {ScriptValue::fromInt(handle),
                                         ScriptValue::fromInt(50)}).isNull())
        << "m2 should have been dropped (pending full), not queued";

    // report removes pending -> the queue accepts again
    EXPECT_TRUE(call(inbox_, "report", {ScriptValue::fromInt(handle),
                                        ScriptValue::fromString("m1"),
                                        ScriptValue::fromString(R"({"ok":true})")}).asBool());

    // Push string/number/boolean/array payloads one each, consume in order to verify the five conversions
    ASSERT_TRUE(push(R"({"type":"inbox.message","msgId":"m3","payload":"hello"})"));
    ScriptValue m3;
    ASSERT_TRUE(waitUntil([&] {
        m3 = call(inbox_, "consume", {ScriptValue::fromInt(handle), ScriptValue::fromInt(50)});
        return !m3.isNull();
    })) << "m3 never arrived";
    EXPECT_EQ(m3.get("msgId")->asString(), "m3");
    EXPECT_EQ(m3.get("payload")->asString(), "hello"); // string as-is
    EXPECT_TRUE(call(inbox_, "report", {ScriptValue::fromInt(handle),
                                        ScriptValue::fromString("m3")}).asBool());

    ASSERT_TRUE(push(R"({"type":"inbox.message","msgId":"m4","payload":42})"));
    ScriptValue m4;
    ASSERT_TRUE(waitUntil([&] {
        m4 = call(inbox_, "consume", {ScriptValue::fromInt(handle), ScriptValue::fromInt(50)});
        return !m4.isNull();
    })) << "m4 never arrived";
    EXPECT_EQ(m4.get("payload")->asInt(), 42);
    EXPECT_TRUE(call(inbox_, "report", {ScriptValue::fromInt(handle),
                                        ScriptValue::fromString("m4")}).asBool());

    ASSERT_TRUE(push(R"({"type":"inbox.message","msgId":"m5","payload":true})"));
    ScriptValue m5;
    ASSERT_TRUE(waitUntil([&] {
        m5 = call(inbox_, "consume", {ScriptValue::fromInt(handle), ScriptValue::fromInt(50)});
        return !m5.isNull();
    })) << "m5 never arrived";
    EXPECT_EQ(m5.get("payload")->asBool(), true);
    EXPECT_TRUE(call(inbox_, "report", {ScriptValue::fromInt(handle),
                                        ScriptValue::fromString("m5")}).asBool());

    ASSERT_TRUE(push(R"({"type":"inbox.message","msgId":"m6","payload":[1,2]})"));
    ScriptValue m6;
    ASSERT_TRUE(waitUntil([&] {
        m6 = call(inbox_, "consume", {ScriptValue::fromInt(handle), ScriptValue::fromInt(50)});
        return !m6.isNull();
    })) << "m6 never arrived";
    ASSERT_TRUE(m6.get("payload")->isArray());
    EXPECT_EQ(m6.get("payload")->arrayVal.size(), 2u);
    EXPECT_TRUE(call(inbox_, "report", {ScriptValue::fromInt(handle),
                                        ScriptValue::fromString("m6")}).asBool());

    // inbox.message without msgId -> defensive drop, not enqueued
    ASSERT_TRUE(push(R"({"type":"inbox.message","payload":"no-id"})"));
    EXPECT_TRUE(call(inbox_, "consume", {ScriptValue::fromInt(handle),
                                         ScriptValue::fromInt(80)}).isNull());

    EXPECT_TRUE(call(inbox_, "disconnect", {ScriptValue::fromInt(handle)}).asBool());
    EXPECT_FALSE(call(inbox_, "isConnected", {ScriptValue::fromInt(handle)}).asBool());
}

// ========== connect called twice: reuses the same client (clientId scan hit + "Already connected") ==========

TEST_F(InboxDownlinkCoverageTest, ConnectTwiceReusesClientAndHandle) {
    auto first = connectInbox(30000, 100);
    ASSERT_TRUE(asBool(first, "success"));
    const int handle = asInt(first, "handle");

    // Second createClient with the same id: the clientId scan hits and returns the same handle; InboxClient::connect
    // short-circuits to true for a running client -> glue success and handle unchanged
    auto second = connectInbox(30000, 100);
    ASSERT_TRUE(asBool(second, "success"));
    EXPECT_EQ(asInt(second, "handle"), handle);

    call(inbox_, "disconnect", {ScriptValue::fromInt(handle)});
}

// ========== payload null / float conversion (batch 11 supplement: the two remaining types of the five-type conversion) ==========

TEST_F(InboxDownlinkCoverageTest, ConsumeNullAndFloatPayloadVariants) {
    auto conn = connectInbox(30000, 100);
    ASSERT_TRUE(asBool(conn, "success"));
    const int handle = asInt(conn, "handle");
    ASSERT_GT(handle, 0);
    ASSERT_TRUE(waitUntil([&] { return waitForSession() >= 0; })) << "server never saw the session";

    // payload:null -> ScriptValue::null() (479); the message object still carries the payload key (507)
    ASSERT_TRUE(push(R"({"type":"inbox.message","msgId":"n1","payload":null,"timestamp":7})"));
    ScriptValue n1;
    ASSERT_TRUE(waitUntil([&] {
        n1 = call(inbox_, "consume", {ScriptValue::fromInt(handle), ScriptValue::fromInt(50)});
        return !n1.isNull();  // the criterion is a non-null message object; the payload itself should be null
    })) << "n1 never arrived";
    EXPECT_EQ(n1.get("msgId")->asString(), "n1");
    ASSERT_NE(n1.get("payload"), nullptr);
    EXPECT_TRUE(n1.get("payload")->isNull());
    EXPECT_TRUE(call(inbox_, "report", {ScriptValue::fromInt(handle),
                                        ScriptValue::fromString("n1")}).asBool());

    // payload:1.5 -> fromFloat (line 487)
    ASSERT_TRUE(push(R"({"type":"inbox.message","msgId":"f1","payload":1.5})"));
    ScriptValue f1;
    ASSERT_TRUE(waitUntil([&] {
        f1 = call(inbox_, "consume", {ScriptValue::fromInt(handle), ScriptValue::fromInt(50)});
        return !f1.isNull();
    })) << "f1 never arrived";
    EXPECT_DOUBLE_EQ(f1.get("payload")->asFloat(), 1.5);
    EXPECT_TRUE(call(inbox_, "report", {ScriptValue::fromInt(handle),
                                        ScriptValue::fromString("f1")}).asBool());

    call(inbox_, "disconnect", {ScriptValue::fromInt(handle)});
}

// ========== crypt.deriveKey: iter=0 -> PBKDF2 rejects -> KDF failure branch ==========

TEST(CryptDeriveKeyFailureTest, ZeroIterationsFailsDerivation) {
    // OpenSSL PBKDF2 requires iter >= 1: iter=0 makes EVP_KDF_derive return <=0,
    // reaching the error-cleanup branch (ctx/kdf free + error log + empty string)
    EXPECT_EQ(wingman::crypt::deriveKey("password", "aabbccdd", 0, 32), "");
    // Control: a valid iter derives normally (64 hex chars = 32 bytes)
    const std::string key = wingman::crypt::deriveKey("password", "aabbccdd", 1000, 32);
    EXPECT_EQ(key.size(), 64u);
}

} // namespace
