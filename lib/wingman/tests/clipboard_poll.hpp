#pragma once

// Polling helper for post-write clipboard queries (used with ClipboardLockGuard).
//
// The X11 backend (x11_clipboard.cpp) forks an xclip on every setText/clear and
// takes over the CLIPBOARD selection only after that daemonizes — a true return
// from setText only means the child process has started; ownership transfer is
// asynchronous. Querying immediately after a write (getText/isEmpty/hasText/…)
// can hit the stale owner left over from the previous write: under high load
// across the full suite, this has repeatedly produced flaky results — reading
// back the previous test's old content, or isEmpty still false after clear
// (recorded in both this batch and batch 6).
//
// Poll until a predicate holds instead of sleeping a fixed duration: backends
// where a hit is immediately true (the Windows openClipboard mutex, the in-memory
// stub) return on the first query with zero waiting.
//
// Assertion-direction discipline: post-write/post-clear assertions always wait
// positively for the final state (EXPECT_TRUE(waitFor(<terminal predicate>)));
// never write EXPECT_FALSE(waitFor(pred)) — the latter demands the very first
// read already be the terminal state, i.e. it races the async takeover window:
// before takeover completes, the stale owner (or the empty state established by
// clear) is still in place, so a t=0 read hits the opposite state and produces a
// false red (observed on ClipboardTest.IsEmpty at load ~27 in the 2026-09-30
// full-suite gate; 5 instances of the same shape were closed together).

#include <chrono>
#include <thread>

namespace clipboard_test {

template <typename Pred>
bool waitFor(Pred&& pred, int attempts = 40) {
    for (int i = 0; i < attempts; ++i) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return pred(); // final value is handed to the caller's assertion to report the diff
}

} // namespace clipboard_test
