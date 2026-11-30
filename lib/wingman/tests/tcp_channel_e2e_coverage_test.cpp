#include <gtest/gtest.h>
#include "platform/common/tcp_channel.hpp"

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <csignal>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

using namespace wingman::ipc;

// tcp_channel.cpp batch-8 coverage closure (2026-09-23): tcp_channel_test.cpp covered
// value semantics and normal send/receive round trips; this file drives real socket error paths --
// server invalid address/port in use/accept interruption, client invalid host fallback and retry
// exhaustion, raw byte frame attacks (zero length / oversized frame / bad JSON / missing fields /
// two payload shapes), and send failure after peer RST. All over 127.0.0.1 loopback, no external network.

namespace {

	int pickPort(int base) {
		return base + (rand() % 500);
	}

	int connectRaw(int port) {
		int fd = ::socket(AF_INET, SOCK_STREAM, 0);
		if (fd < 0) return -1;
		sockaddr_in addr{};
		addr.sin_family = AF_INET;
		addr.sin_port = htons(static_cast<uint16_t>(port));
		addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
			::close(fd);
			return -1;
		}
		return fd;
	}

	// 4-byte length header + payload; an empty `bytes` sends only the zero-length header
	bool sendRawFrame(int fd, const std::string& bytes) {
		uint32_t len = static_cast<uint32_t>(bytes.size()); // Protocol length header uses host order (product sendRaw does no byte-order conversion)
		if (::send(fd, &len, sizeof(len), 0) != sizeof(len)) return false;
		if (!bytes.empty()) {
			return ::send(fd, bytes.data(), bytes.size(), 0) ==
				   static_cast<ssize_t>(bytes.size());
		}
		return true;
	}

	int connectRawRetry(int port) {
		// Connecting before the background server thread finishes bind/listen may fail, so retry
		for (int i = 0; i < 100; ++i) {
			int fd = connectRaw(port);
			if (fd >= 0) return fd;
			std::this_thread::sleep_for(std::chrono::milliseconds(15));
		}
		return -1;
	}

	std::string recvRawBytes(int fd, size_t want) {
		std::string out;
		char buf[4096];
		while (out.size() < want) {
			// Read only the remaining bytes so one recv does not swallow the next frame and block later steps
			ssize_t n = ::recv(fd, buf, want - out.size(), 0);
			if (n <= 0) break;
			out.append(buf, static_cast<size_t>(n));
		}
		return out;
	}

	// Read one frame (4-byte length header + body); return a fragment if len is invalid or peer closes
	std::string recvOneFrame(int fd) {
		auto head = recvRawBytes(fd, 4);
		if (head.size() < 4) return head;
		uint32_t netLen = 0;
		std::memcpy(&netLen, head.data(), 4);
		uint32_t bodyLen = netLen; // Host order
		if (bodyLen == 0 || bodyLen > 10u * 1024 * 1024) return head;
		return head + recvRawBytes(fd, bodyLen);
	}

} // anonymous namespace

class TcpE2ECoverageTest : public ::testing::Test {
protected:
	void SetUp() override {
		// Sending to an RST peer triggers SIGPIPE by default and kills the process; masked in tests
		::signal(SIGPIPE, SIG_IGN);
	}
};

// ========== server error paths ==========

// Invalid IP literal: inet_pton fails -> close socket + Error state + error callback
TEST_F(TcpE2ECoverageTest, ServerInvalidHostFailsWithErrorCallback) {
	int fired = 0;
	{
		TcpChannel server(true, "not-an-ip", pickPort(20100));
		server.setErrorCallback([&fired](const std::string&) { ++fired; });
		EXPECT_FALSE(server.connect(""));
		EXPECT_EQ(server.getState(), IpcState::Error);
		EXPECT_FALSE(server.isConnected());
	}
	EXPECT_EQ(fired, 1);
}

// Port in use: bind fails -> Error + callback
TEST_F(TcpE2ECoverageTest, ServerBindFailsWhenPortTaken) {
	int port = pickPort(20400);

	int holder = ::socket(AF_INET, SOCK_STREAM, 0);
	ASSERT_GE(holder, 0);
	int opt = 1;
	::setsockopt(holder, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
	sockaddr_in addr{};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = htons(static_cast<uint16_t>(port));
	ASSERT_EQ(::bind(holder, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)), 0);
	ASSERT_EQ(::listen(holder, 1), 0);

	int fired = 0;
	{
		TcpChannel server(true, "127.0.0.1", port);
		server.setErrorCallback([&fired](const std::string&) { ++fired; });
		EXPECT_FALSE(server.connect(""));
		EXPECT_EQ(server.getState(), IpcState::Error);
	}
	EXPECT_EQ(fired, 1);
	::close(holder);
}

// disconnect while accept is blocked: listen socket shutdown/close branch + accept failure branch
TEST_F(TcpE2ECoverageTest, DisconnectDuringAcceptUnblocksServer) {
	int port = pickPort(20600);
	TcpChannel server(true, "127.0.0.1", port);

	std::thread serverThread([&server]() { server.connect(""); });
	std::this_thread::sleep_for(std::chrono::milliseconds(100));

	server.disconnect();
	serverThread.join();

	EXPECT_FALSE(server.isConnected());
	// After accept returns INVALID the server thread calls setState(Error), racing with
	// disconnect's setState(Disconnected); either final state proves accept was unblocked
	IpcState finalState = server.getState();
	EXPECT_TRUE(finalState == IpcState::Disconnected || finalState == IpcState::Error);
}

// ========== client error paths ==========

// Invalid host falls back to LOOPBACK, then retries are exhausted (~5s): 278 fallback + 289 retry + 292-296 failure
TEST_F(TcpE2ECoverageTest, ClientTimesOutAfterRetries) {
	int port = pickPort(20800); // Port with no listener
	TcpChannel client(false, "bogus-host", port);
	auto t0 = std::chrono::steady_clock::now();
	EXPECT_FALSE(client.connect(""));
	auto elapsed = std::chrono::steady_clock::now() - t0;
	EXPECT_GE(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 4000);
	EXPECT_EQ(client.getState(), IpcState::Error);
}

// Endpoint without a colon: treated entirely as host
TEST_F(TcpE2ECoverageTest, EndpointWithoutColonTreatedAsHost) {
	int port = pickPort(21000);
	TcpChannel server(true, "127.0.0.1", port);
	std::thread serverThread([&server]() {
		server.connect("127.0.0.1"); // No colon -> host_
	});

	// Complete accept with a real client
	TcpChannel client(false, "127.0.0.1", port);
	EXPECT_TRUE(client.connect(""));

	serverThread.join();
	EXPECT_TRUE(server.isConnected());

	client.disconnect();
	server.disconnect();
}

// Reentrant startReceiving: returns immediately if joinable
TEST_F(TcpE2ECoverageTest, StartReceivingTwiceIsNoOp) {
	int port = pickPort(21200);
	TcpChannel server(true, "127.0.0.1", port);
	std::thread serverThread([&server]() { server.connect(""); });

	TcpChannel client(false, "127.0.0.1", port);
	EXPECT_TRUE(client.connect(""));
	serverThread.join();

	server.startReceiving();
	EXPECT_NO_THROW(server.startReceiving()); // Second call: joinable -> return

	client.disconnect();
	server.disconnect();
}

// ========== frame protocol error injection (raw client -> server) ==========

// Zero-length frame: invalid length -> receiveLoop exits -> Disconnected
TEST_F(TcpE2ECoverageTest, ZeroLengthFrameTerminatesLoop) {
	int port = pickPort(21400);
	TcpChannel server(true, "127.0.0.1", port);
	std::thread serverThread([&server]() { server.connect(""); });

	int fd = connectRawRetry(port);
	ASSERT_GE(fd, 0);
	serverThread.join();
	EXPECT_TRUE(server.isConnected());

	server.startReceiving();
	EXPECT_TRUE(sendRawFrame(fd, ""));

	// Wait for receiveLoop to consume the bad frame and exit
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	EXPECT_EQ(server.getState(), IpcState::Disconnected);

	::close(fd);
	server.disconnect();
}

// Oversized frame (declared >10MB): rejected the same way
TEST_F(TcpE2ECoverageTest, OversizedLengthFrameTerminatesLoop) {
	int port = pickPort(21600);
	TcpChannel server(true, "127.0.0.1", port);
	std::thread serverThread([&server]() { server.connect(""); });

	int fd = connectRawRetry(port);
	ASSERT_GE(fd, 0);
	serverThread.join();
	server.startReceiving();

	uint32_t bogus = 11u * 1024 * 1024; // Host order
	ASSERT_EQ(::send(fd, &bogus, sizeof(bogus), 0), static_cast<ssize_t>(sizeof(bogus)));

	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	EXPECT_EQ(server.getState(), IpcState::Disconnected);

	::close(fd);
	server.disconnect();
}

// Peer disappears after a valid length header: payload recv fails -> exit
TEST_F(TcpE2ECoverageTest, TruncatedPayloadTerminatesLoop) {
	int port = pickPort(21800);
	TcpChannel server(true, "127.0.0.1", port);
	std::thread serverThread([&server]() { server.connect(""); });

	int fd = connectRawRetry(port);
	ASSERT_GE(fd, 0);
	serverThread.join();
	server.startReceiving();

	// Declare a 64-byte payload, then close the sender immediately (RST is faster: SO_LINGER 0)
	uint32_t len = 64; // Host order
	ASSERT_EQ(::send(fd, &len, sizeof(len), 0), static_cast<ssize_t>(sizeof(len)));
	linger lg{};
	lg.l_onoff = 1;
	lg.l_linger = 0;
	::setsockopt(fd, SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
	::close(fd);

	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	EXPECT_EQ(server.getState(), IpcState::Disconnected);

	server.disconnect();
}

// Frame content matrix: bad JSON / missing fields / payload as string or object
TEST_F(TcpE2ECoverageTest, FrameContentMatrix) {
	int port = pickPort(22000);
	TcpChannel server(true, "127.0.0.1", port);

	std::mutex mtx;
	std::vector<IpcMessage> got;
	server.setMessageCallback([&](IpcMessage msg) {
		std::lock_guard<std::mutex> lock(mtx);
		got.push_back(msg);
	});

	std::thread serverThread([&server]() { server.connect(""); });
	int fd = connectRawRetry(port);
	ASSERT_GE(fd, 0);
	serverThread.join();
	server.startReceiving();

	// 1) Bad JSON -> Error message, connection stays up
	EXPECT_TRUE(sendRawFrame(fd, "not-json-at-all{{{"));
	// 2) Missing fields -> all defaults
	EXPECT_TRUE(sendRawFrame(fd, R"({"type":7})"));
	// 3) payload is a string
	EXPECT_TRUE(sendRawFrame(fd, R"({"type":1,"method":"m1","payload":"plain-text"})"));
	// 4) payload is an object -> stored as dump
	EXPECT_TRUE(sendRawFrame(fd, R"({"type":2,"method":"m2","payload":{"a":1}})"));

	// Wait for callbacks
	for (int i = 0; i < 50 && [&]() { std::lock_guard<std::mutex> lock(mtx); return got.size(); }() < 4; ++i) {
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}

	std::lock_guard<std::mutex> lock(mtx);
	ASSERT_EQ(got.size(), 4u);
	EXPECT_EQ(got[0].type, IpcMessageType::Error); // Bad JSON
	EXPECT_EQ(got[1].type, static_cast<IpcMessageType>(7));
	EXPECT_EQ(got[1].method, "");
	EXPECT_EQ(got[1].id, 0u);
	EXPECT_EQ(got[1].timestamp, 0u);
	EXPECT_EQ(got[1].payload, "");
	EXPECT_EQ(got[2].type, static_cast<IpcMessageType>(1));
	EXPECT_EQ(got[2].method, "m1");
	EXPECT_EQ(got[2].payload, "plain-text"); // String taken verbatim
	EXPECT_EQ(got[3].payload, R"({"a":1})"); // Object dump

	// Connection still alive (bad JSON is non-fatal): another frame is still received
	EXPECT_TRUE(server.isConnected());
	::close(fd);
	server.disconnect();
}

// Empty payload serialization: peer receives payload as an empty object (not a missing field)
TEST_F(TcpE2ECoverageTest, EmptyPayloadSerializedAsObject) {
	int port = pickPort(22200);
	TcpChannel server(true, "127.0.0.1", port);
	std::thread serverThread([&server]() { server.connect(""); });

	int fd = connectRawRetry(port);
	ASSERT_GE(fd, 0);
	serverThread.join();

	IpcMessage msg; // Empty payload
	EXPECT_TRUE(server.send(msg));

	auto bytes = recvOneFrame(fd);
	ASSERT_GE(bytes.size(), 8u);
	uint32_t netLen = 0;
	std::memcpy(&netLen, bytes.data(), 4);
	uint32_t bodyLen = netLen; // Host order
	ASSERT_EQ(bytes.size(), 4u + bodyLen);
	std::string body = bytes.substr(4, bodyLen);
	EXPECT_NE(body.find("\"payload\":{}"), std::string::npos);

	::close(fd);
	server.disconnect();
}

// send after peer closes: eventually fails and enters Error (SIGPIPE masked)
TEST_F(TcpE2ECoverageTest, SendAfterPeerResetFails) {
	int port = pickPort(22400);
	TcpChannel server(true, "127.0.0.1", port);
	std::thread serverThread([&server]() { server.connect(""); });

	int fd = connectRawRetry(port);
	ASSERT_GE(fd, 0);
	serverThread.join();
	EXPECT_TRUE(server.isConnected());

	// Peer closes with RST (SO_LINGER 0)
	linger lg{};
	lg.l_onoff = 1;
	lg.l_linger = 0;
	::setsockopt(fd, SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
	::close(fd);
	std::this_thread::sleep_for(std::chrono::milliseconds(200));

	// First send may succeed (kernel buffer); after RST arrives it must fail -- loop until failure
	bool failed = false;
	for (int i = 0; i < 6 && !failed; ++i) {
		failed = !server.send(IpcMessage{});
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}
	EXPECT_TRUE(failed);
	EXPECT_EQ(server.getState(), IpcState::Error);

	server.disconnect();
}

#else // _WIN32

// On Windows tcp_channel_test.cpp already covers stub/normal paths (same structure); this file's
// error injection uses POSIX primitives and does not participate on Windows
TEST(TcpE2ECoverageSkipped, NotApplicableOnWindows) {
	GTEST_SKIP() << "TCP e2e error injection runs on POSIX only";
}

#endif // _WIN32
