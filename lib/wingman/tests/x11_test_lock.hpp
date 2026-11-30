#pragma once

// Cross-process serialization guard for X11 window tests.
//
// Window enumeration depends on root-window EWMH properties (_NET_CLIENT_LIST / _NET_ACTIVE_WINDOW),
// which are global X server state: under ctest -j, test processes writing the same root properties
// overwrite each other (enumeration results / foreground window assertions get interleaved). Focus and
//
// other server-level state behaves the same way. Use a flock lock file to serialize the sections that
// touch global X server window state across all test processes (same pattern as clipboard_lock_guard.hpp,
// different lock surface: clipboard locks selection ownership, this guard locks root properties/focus). No-op on Windows, where this surface does not exist.

#if defined(_WIN32)

class X11ServerLockGuard {};

#else

#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

class X11ServerLockGuard {
public:
    X11ServerLockGuard() {
        fd_ = ::open("/tmp/wingman_test_x11_window.lock", O_RDONLY | O_CREAT, 0666);
        if (fd_ == -1) {
            return;  // If the lock file is unavailable, fall back to no lock (do not magnify failures via test infrastructure)
        }
        while (::flock(fd_, LOCK_EX) != 0) {
            if (errno != EINTR) {
                ::close(fd_);
                fd_ = -1;
                return;
            }
        }
    }

    ~X11ServerLockGuard() {
        if (fd_ != -1) {
            ::flock(fd_, LOCK_UN);
            ::close(fd_);
        }
    }

    X11ServerLockGuard(const X11ServerLockGuard&) = delete;
    X11ServerLockGuard& operator=(const X11ServerLockGuard&) = delete;

private:
    int fd_ = -1;
};

#endif // _WIN32
