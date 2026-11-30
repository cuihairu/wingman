#if defined(__linux__)

#include "platform_x11_test_common.hpp"

TEST_F(X11PlatformTest, InotifyBackendNameAndFileRecursiveEarlyOut) {
    auto& watcher = wingman::FileWatcher::instance();
    EXPECT_EQ(watcher.getBackendName(), "inotify");

    // recursive=true on a regular file: the recursive walk exits early when the root is not a directory (line 163),
    // while the watch on the file itself is still set up, then cleaned up
    const std::string filePath = "/tmp/wingman_batch11_inotify_probe.txt";
    {
        std::ofstream file(filePath);
        file << "probe";
    }
    const uint64_t id = watcher.watch(
        filePath, true, [](const wingman::platform::FileChange&) {});
    EXPECT_NE(id, 0u);
    EXPECT_TRUE(watcher.unwatch(id));
    std::remove(filePath.c_str());
}

// Standalone inotify instance: recursive-walk permission skip + callback exception swallowing + shutdown cleanup
TEST_F(X11PlatformTest, InotifyCallbackExceptionRecursivePermissionAndShutdownCleanup) {
    auto watcher = wingman::platform::linux::createInotifyFileWatcher();
    ASSERT_NE(watcher, nullptr);
    // The factory already calls initialize internally (x11_factory.cpp createInotifyFileWatcher);
    // the idempotent guard makes a second call safely return true without rebuilding pollThread_
    EXPECT_TRUE(watcher->initialize());
    EXPECT_TRUE(watcher->getBackendInfo().isInitialized);

    namespace fs = std::filesystem;
    const std::string root = "/tmp/wingman_batch11_inotify_" + std::to_string(::getpid());
    fs::remove_all(root);
    fs::create_directories(root + "/sub");
    // Recursive-walk permission-error branch (lines 170-173): blocked has no read permission, so iterator
    // increment errors are skipped one by one (bypassed under root, not triggered but harmless to the case's semantics)
    fs::create_directories(root + "/blocked");
    ::chmod((root + "/blocked").c_str(), 0000);

    // The callback counts first, then throws → swallowed by pollThread's catch (lines 289-293); watcher is unaffected
    std::atomic<int> callbackCalls{0};
    const uint64_t id = watcher->watch(root, /*recursive=*/true,
        [&callbackCalls](const wingman::platform::FileChange&) {
            ++callbackCalls;
            throw std::runtime_error("batch11 inotify callback boom");
        });
    ASSERT_NE(id, 0u);
    ::chmod((root + "/blocked").c_str(), 0755); // restore once the walk is done, avoid leftovers

    {
        std::ofstream f(root + "/sub/probe.txt");
        f << "batch11";
    }
    // Event dispatch is asynchronous on pollThread, so poll and wait (up to ~3s)
    bool sawCallback = false;
    for (int i = 0; i < 30 && !sawCallback; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        sawCallback = callbackCalls.load() > 0;
    }
    EXPECT_TRUE(sawCallback); // the callback did run and the exception was swallowed (watcher survives for shutdown)

    // shutdown runs the inotify_rm_watch cleanup loop over active watches (lines 38-44)
    watcher->shutdown();
    watcher.reset();
    std::error_code ec;
    fs::remove_all(root, ec);
}

#endif // __linux__

