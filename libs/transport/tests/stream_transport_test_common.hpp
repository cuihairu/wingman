#pragma once
/**
 * Stream / Session / Channel / Transport integration tests
 * Verify stream channels, sessions, channel multiplexing, and transport over local loopback TCP.
 */

#include <gtest/gtest.h>
#include "wingman/transport/stream_type.hpp"
#include "wingman/transport/stream_channel.hpp"
#include "wingman/transport/stream_manager.hpp"
#include "wingman/transport/transport.hpp"
#include "wingman/transport/transport_client.hpp"
#include "wingman/transport/transport_server.hpp"
#include <asio.hpp>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <optional>
#include <random>
#include <thread>

#ifndef _WIN32
    #include <fcntl.h>
    #include <sys/resource.h>
#endif

using namespace std::chrono_literals;
using namespace wingman::transport;

// Pick a free port (probe by binding then releasing it)
inline int findFreePort() {
    asio::io_context io;
    asio::ip::tcp::acceptor acceptor(io);
    asio::ip::tcp::endpoint endpoint(asio::ip::make_address("127.0.0.1"), 0);
    acceptor.open(endpoint.protocol());
    acceptor.bind(endpoint);
    auto port = acceptor.local_endpoint().port();
    acceptor.close();
    return static_cast<int>(port);
}

#ifndef _WIN32
// Lower the RLIMIT_NOFILE soft limit to the number of currently open fds so the
// next ::socket() fails with EMFILE; restore the original value on destruction.
// RLIMIT is process-wide but safe under serial gtest execution (all fixture
// background threads are joined during teardown).
class FdExhaustionGuard {
public:
    FdExhaustionGuard() {
        ::getrlimit(RLIMIT_NOFILE, &original_);

        // Linux checks EMFILE against the number of the newly allocated fd
        // (number >= soft), not the count of open fds. In separate ctest processes
        // or on CI runners fd numbers can be sparse (e.g. {0,1,2,3,4,900}, with an
        // occupied number above the open count), so lowering soft to the open count
        // leaves low free numbers available and socket() still succeeds (seen on CI).
        // Instead lower soft to the lowest free fd number: the preferred number for
        // any new allocation is then >= soft, regardless of fd layout.
        rlim_t lowestFree = 0;
        while (::fcntl(static_cast<int>(lowestFree), F_GETFD) != -1) {
            ++lowestFree;
        }

        rlimit exhausted{lowestFree, original_.rlim_max};
        ::setrlimit(RLIMIT_NOFILE, &exhausted);
    }

    ~FdExhaustionGuard() {
        ::setrlimit(RLIMIT_NOFILE, &original_);
    }

    FdExhaustionGuard(const FdExhaustionGuard&) = delete;
    FdExhaustionGuard& operator=(const FdExhaustionGuard&) = delete;

private:
    rlimit original_{};
};
#endif

class DataSink {
public:
    void append(const uint8_t* data, size_t size) {
        std::lock_guard<std::mutex> lock(mutex_);
        buffer.insert(buffer.end(), data, data + size);
        cv.notify_all();
    }

    bool waitForSize(size_t expected, std::chrono::milliseconds timeout = 2s) {
        std::unique_lock<std::mutex> lock(mutex_);
        return cv.wait_for(lock, timeout, [&] { return buffer.size() >= expected; });
    }

    std::vector<uint8_t> data() {
        std::lock_guard<std::mutex> lock(mutex_);
        return buffer;
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        buffer.clear();
    }

private:
    std::mutex mutex_;
    std::condition_variable cv;
    std::vector<uint8_t> buffer;
};

