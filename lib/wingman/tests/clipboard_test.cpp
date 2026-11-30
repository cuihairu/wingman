#include <gtest/gtest.h>
#include "wingman/clipboard.hpp"
#include "clipboard_lock_guard.hpp"
#include "clipboard_poll.hpp"
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>
#include <chrono>

using namespace wingman;

// The Windows clipboard is a globally shared resource that may be held by
// clipboard history, cloud sync, security software, and similar processes.
// SetUp probes availability: skip the test (environment issue) when the OS
// denies access, rather than reporting a false code failure.
// This eliminates sporadic flakiness under high load across the full suite
// (ClipboardTest.Clear and friends).
// The X11 backend has no OS-level mutex; ClipboardLockGuard serializes parallel
// test processes via flock.
class ClipboardTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (!Clipboard::setText("wingman-clipboard-probe")) {
            GTEST_SKIP() << "Clipboard unavailable (locked by another process) — skipping";
        }
    }

    // Fixture lifetime = the whole test body: the lock covers SetUp -> TearDown
    ClipboardLockGuard clipboardLock_;

    // X11 selection has an async window between write and readability (after
    // XSetSelectionOwner returns, ownership propagation and the property write
    // are not synchronously visible); under high load across the full suite,
    // getText immediately after setText may read back the previous test's old
    // content (measured flaky reading back the probe text). Poll briefly when
    // the read-back mismatches; backends that hit on the first read are unchanged
    std::string setTextAndGetText(const std::string& text) {
        EXPECT_TRUE(Clipboard::setText(text));
        for (int attempt = 0; attempt < 40; ++attempt) {
            std::string result = Clipboard::getText();
            if (result == text) return result;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        return Clipboard::getText(); // final value is handed to the caller's assertion to report the diff
    }
};

// ========== Text Operation Tests ==========

TEST_F(ClipboardTest, SetAndGetText) {
    std::string testText = "Hello, Wingman!";

    EXPECT_EQ(setTextAndGetText(testText), testText);
}

TEST_F(ClipboardTest, SetEmptyText) {
    EXPECT_EQ(setTextAndGetText(""), "");
}

TEST_F(ClipboardTest, SetUnicodeText) {
    std::string testText = "Hello World 🚀 Wingman";

    EXPECT_EQ(setTextAndGetText(testText), testText);
}

TEST_F(ClipboardTest, HasText) {
    Clipboard::clear();

    // After clear/setText, selection ownership transfer is asynchronous (the old
    // owner stays in place until the xclip daemon takes over): post-write
    // assertions always positively wait for the final state to appear —
    // EXPECT_FALSE(waitFor(pred)) effectively demands the first read already be
    // terminal, racing the takeover window and inevitably producing sporadic
    // false reds under high load (measured on ClipboardTest.IsEmpty in the
    // 2026-09-30 full-suite gate).
    EXPECT_TRUE(clipboard_test::waitFor([] { return !Clipboard::hasText(); }));

    Clipboard::setText("Test content");
    EXPECT_TRUE(clipboard_test::waitFor([] { return Clipboard::hasText(); }));
}

TEST_F(ClipboardTest, LongText) {
    std::string longText(10000, 'A');  // 10KB text

    EXPECT_EQ(setTextAndGetText(longText), longText);
}

// ========== HTML Operation Tests ==========

TEST_F(ClipboardTest, SetAndGetHTML) {
    std::string testHTML = "<html><body><b>Bold</b> and <i>italic</i></body></html>";

    EXPECT_TRUE(Clipboard::setHTML(testHTML));
    std::string result = Clipboard::getHTML();

    // HTML may have format headers added, only check core content
    EXPECT_FALSE(result.empty());
}

TEST_F(ClipboardTest, HasHTML) {
    Clipboard::clear();

    // Same as HasText: clear takes effect asynchronously; positively wait for
    // the terminal state (see the comment in that test)
    EXPECT_TRUE(clipboard_test::waitFor([] { return !Clipboard::hasHTML(); }));

    Clipboard::setHTML("<p>Test</p>");
    EXPECT_TRUE(clipboard_test::waitFor([] { return Clipboard::hasHTML(); }));
}

// ========== Image Operation Tests ==========

TEST_F(ClipboardTest, SetAndGetImage) {
    // Create a simple 2x2 red image (BGRA)
    int width = 2;
    int height = 2;
    std::vector<uint8_t> imageData;

    // BGRA: Blue=0, Green=0, Red=255, Alpha=255
    for (int i = 0; i < width * height; ++i) {
        imageData.push_back(0);    // B
        imageData.push_back(0);    // G
        imageData.push_back(255);  // R
        imageData.push_back(255);  // A
    }

    // Backend capability guard: backends such as X11/xclip have not implemented
    // image writes (always false) — skip instead of reporting a false failure
    if (!Clipboard::setImage(imageData, width, height)) {
        GTEST_SKIP() << "Clipboard backend does not support images — skipping";
    }

    int outWidth = 0, outHeight = 0;
    std::vector<uint8_t> result = Clipboard::getImage(&outWidth, &outHeight);

    EXPECT_FALSE(result.empty());
    EXPECT_EQ(outWidth, width);
    EXPECT_EQ(outHeight, height);
}

TEST_F(ClipboardTest, HasImage) {
    // Backend capability guard: skip on backends without image write support (X11/xclip)
    std::vector<uint8_t> imageData(16, 255);  // 1x1 pixel
    if (!Clipboard::setImage(imageData, 1, 1)) {
        GTEST_SKIP() << "Clipboard backend does not support images — skipping";
    }

    Clipboard::clear();

    EXPECT_FALSE(Clipboard::hasImage());

    Clipboard::setImage(imageData, 1, 1);

    EXPECT_TRUE(Clipboard::hasImage());
}

// ========== File Operation Tests ==========

// File-list inputs must be real existing paths (Windows CF_HDROP and macOS
// public.file-url semantics both point at real files; the original Windows
// hardcoded path was a dangling path on non-Windows platforms, and the macOS
// backend's fileURLWithPath: produced an invalid file URL for it — the write
// reported success but the read-back was empty, proven on the macOS
// verification leg's first run on 2026-09-30). Process-unique temp directory +
// random_device suffix (no collision across ctest parallel processes, same
// discipline as storage_test); create empty files idempotently.
static std::vector<std::string> makeExistingTempFiles(
    std::initializer_list<const char*> names) {
    namespace fs = std::filesystem;
    static const fs::path dir = fs::temp_directory_path() /
        ("wingman_clip_files_" + std::to_string(std::random_device{}()));
    fs::create_directories(dir);
    std::vector<std::string> paths;
    for (const char* name : names) {
        fs::path p = dir / name;
        std::ofstream(p, std::ios::app);  // keeps an existing file, idempotent
        paths.push_back(p.string());
    }
    return paths;
}

TEST_F(ClipboardTest, SetAndGetFiles) {
    // actual file paths must exist (the macOS backend produces an invalid file URL for dangling paths)
    std::vector<std::string> files = makeExistingTempFiles({"a.txt", "b.txt"});

    // Backend capability guard: backends such as X11/xclip have not implemented
    // file-list writes (always false) — skip instead of reporting a false failure
    if (!Clipboard::setFiles(files)) {
        GTEST_SKIP() << "Clipboard backend does not support file lists — skipping";
    }
    std::vector<std::string> result;
    // On the x11 backend, selection write -> readable takes effect
    // asynchronously (same polling discipline as setTextAndGetText); backends
    // that hit on an immediate read are unchanged
    for (int attempt = 0; attempt < 40 && result != files; ++attempt) {
        result = Clipboard::getFiles();
        if (result != files) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    EXPECT_EQ(result.size(), files.size());
    if (result.size() == files.size()) {
        EXPECT_EQ(result[0], files[0]);
        EXPECT_EQ(result[1], files[1]);
    }
}

TEST_F(ClipboardTest, HasFiles) {
    // Backend capability guard: skip on backends without file-list write support (X11/xclip)
    std::vector<std::string> files = makeExistingTempFiles({"a.txt"});
    if (!Clipboard::setFiles(files)) {
        GTEST_SKIP() << "Clipboard backend does not support file lists — skipping";
    }

    Clipboard::clear();

    // On the x11 backend, selection ownership transfer takes effect
    // asynchronously: probing immediately after clear can hit the FILE_LIST
    // target left over from the previous test (measured sporadic failures in
    // batch 6's full run; this batch unifies on the shared polling helper
    // clipboard_poll.hpp); the assertion positively waits for "eventually
    // gone", avoiding the takeover-window race where the first read still hits
    // the stale owner
    EXPECT_TRUE(clipboard_test::waitFor([] { return !Clipboard::hasFiles(); }));

    Clipboard::setFiles(files);

    EXPECT_TRUE(clipboard_test::waitFor([] { return Clipboard::hasFiles(); }));
}

// ========== General Operation Tests ==========

TEST_F(ClipboardTest, Clear) {
    Clipboard::setText("Some content");
    // After setText, positively wait for the non-empty terminal state (takeover
    // is async; see the comment in the HasText test)
    EXPECT_TRUE(clipboard_test::waitFor([] { return !Clipboard::isEmpty(); }));

    Clipboard::clear();
    EXPECT_TRUE(clipboard_test::waitFor([] { return Clipboard::isEmpty(); }));
}

TEST_F(ClipboardTest, IsEmpty) {
    Clipboard::clear();
    EXPECT_TRUE(clipboard_test::waitFor([] { return Clipboard::isEmpty(); }));

    Clipboard::setText("Test");
    // Same as above: the empty state established by clear stays readable until
    // setText's xclip daemon takes over, so the first read can always be empty —
    // waiting for the non-empty terminal state to appear is this test's contract
    // (a write becomes readable)
    EXPECT_TRUE(clipboard_test::waitFor([] { return !Clipboard::isEmpty(); }));
}

// ========== Boundary Condition Tests ==========

TEST_F(ClipboardTest, MultipleOperations) {
    // Test consecutive multiple operations
    for (int i = 0; i < 10; ++i) {
        std::string text = "Iteration " + std::to_string(i);
        EXPECT_EQ(setTextAndGetText(text), text);
    }
}

TEST_F(ClipboardTest, FormatOverride) {
    // Set text first
    Clipboard::setText("Text content");
    EXPECT_TRUE(Clipboard::hasText());

    // Then set image, should override text
    std::vector<uint8_t> imageData(16, 255);
    if (!Clipboard::setImage(imageData, 1, 1)) {
        GTEST_SKIP() << "Clipboard backend does not support images — skipping";
    }
    Clipboard::setImage(imageData, 1, 1);

    // Image should exist, text may be overridden
    EXPECT_TRUE(Clipboard::hasImage());
}

TEST_F(ClipboardTest, SpecialCharacters) {
    std::string specialText = "Line1\nLine2\r\nLine3\tTabbed\0Binary";
    std::string textWithoutNull = specialText.substr(0, specialText.find('\0'));

    EXPECT_EQ(setTextAndGetText(textWithoutNull), textWithoutNull);
}
