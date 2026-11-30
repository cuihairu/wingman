#if defined(__linux__)

#include "platform_x11_test_common.hpp"

// ========== Clipboard (top-level assembly regression guard + xclip text path) ==========

TEST_F(X11PlatformTest, TopLevelClipboardUsesX11Backend) {
    // Assembly regression guard: the top-level Clipboard was always NullClipboard on Linux,
    // with zero consumers of X11Clipboard repo-wide; with X present it must be wired to the X11/xclip backend.
    EXPECT_EQ(wingman::Clipboard::instance().getBackendName(), "X11/xclip");
}

TEST_F(X11PlatformTest, ClipboardTextRoundtrip) {
    // X11 selection has no cross-process lock: running in parallel with ClipboardTest.* (ctest -j) needs flock serialization
    ClipboardLockGuard clipboardLock;
    auto& clipboard = wingman::Clipboard::instance();
    const std::string payload = "wingman-x11-clipboard-e2e";
    if (!clipboard.setText(payload)) {
        if (!xclipAvailable()) {
            GTEST_SKIP() << "xclip not installed — setText takes the graceful-failure path (runtime optional dependency)";
        }
        FAIL() << "setText failed although xclip is available";
    }
    // xclip holding the selection as a daemon is asynchronous: when setText returns true the new owner may
    // not have taken over yet (observed flaky reads of the previous case's old content under full high-load runs)
    EXPECT_TRUE(clipboard_test::waitFor([&] { return clipboard.getText() == payload; }));
    EXPECT_EQ(clipboard.getText(), payload);
    EXPECT_TRUE(clipboard.hasText());
}

TEST_F(X11PlatformTest, ClipboardFullSurfaceMethods) {
    // Full X11Clipboard interface surface: image stub / file newline joining / format enumeration / clear
    // (empty xclip input = clear the selection, verified in practice). The child-process lines inside the
    // fork+xclip path and the pipe/fork failure branches are not covered; see the CHANGELOG batch-4 entry.
    ClipboardLockGuard clipboardLock;
    auto& clipboard = wingman::Clipboard::instance();
    if (!xclipAvailable()) {
        GTEST_SKIP() << "xclip not installed — runtime optional dependency";
    }

    // The image channel is a stub outside the MVP: always false / empty
    EXPECT_FALSE(clipboard.setImage({1, 2, 3}, 2, 2));
    int w = 9, h = 9;
    EXPECT_TRUE(clipboard.getImage(&w, &h).empty());
    EXPECT_EQ(w, 0);
    EXPECT_EQ(h, 0);
    EXPECT_FALSE(clipboard.hasImage());

    // File list: empty is rejected; non-empty is newline-joined onto the text channel and split by line on read-back
    EXPECT_FALSE(clipboard.setFiles({}));
    const std::vector<std::string> files = {"/tmp/wingman-a.txt", "/tmp/wingman-b.txt"};
    EXPECT_TRUE(clipboard.setFiles(files));
    // xclip takes over the selection asynchronously (same as ClipboardTextRoundtrip), poll for the read-back
    EXPECT_TRUE(clipboard_test::waitFor([&] {
        const auto got = clipboard.getFiles();
        return got.size() == files.size() && got[0] == files[0] && got[1] == files[1];
    }));
    const auto got = clipboard.getFiles();
    ASSERT_EQ(got.size(), files.size());
    EXPECT_EQ(got[0], files[0]);
    EXPECT_EQ(got[1], files[1]);
    EXPECT_TRUE(clipboard.hasFiles());
    EXPECT_TRUE(clipboard.hasText());
    EXPECT_TRUE(clipboard.hasHTML());  // the HTML channel reuses the text implementation

    // Format enumeration + isEmpty consistent with getText
    EXPECT_FALSE(clipboard.getAvailableFormats().empty());
    EXPECT_EQ(clipboard.isEmpty(), clipboard.getText().empty());

    // After clear (empty selection) everything is empty (clear→a new xclip takes over asynchronously, poll for the empty state)
    clipboard.clear();
    EXPECT_TRUE(clipboard_test::waitFor([&] { return clipboard.isEmpty(); }));
    EXPECT_FALSE(clipboard.hasText());
    EXPECT_FALSE(clipboard.hasFiles());

    // Empty clipboard returns no formats + backend metadata (batch-10 top-up: getBackendInfo
    // and the hasText=false enumeration branch were never reached before)
    EXPECT_TRUE(clipboard.getAvailableFormats().empty());
    const auto info = clipboard.getBackendInfo();
    EXPECT_EQ(info.name, "X11/xclip");
}


#endif // __linux__
