#pragma once

// Cross-process serialization guard for clipboard tests.
//
// The clipboard is a globally shared resource: Windows' openClipboard carries
// an OS-level mutex, so multi-process parallel tests are naturally serialized;
// X11 selections have no equivalent lock — when clipboard tests run under
// `ctest -j`, the xclip daemons forked by each process race for CLIPBOARD
// ownership and write->read assertions can be cut in line by another process's
// write (measured 5 race failures on Linux's first -j4 run of the X11 backend).
//
// This guard serializes the "touch the clipboard" test sections across all
// test processes via an flock'd lock file, semantically aligned with the
// implicit lock on the Windows side. No-op implementation on Windows.

#if defined(_WIN32)

class ClipboardLockGuard {};

#else

#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

class ClipboardLockGuard {
public:
    ClipboardLockGuard() {
        fd_ = ::open("/tmp/wingman_test_clipboard.lock", O_RDONLY | O_CREAT, 0666);
        if (fd_ == -1) {
            return;  // fall back to lockless when the lock file is unavailable (test infrastructure must not amplify failures)
        }
        while (::flock(fd_, LOCK_EX) != 0) {
            if (errno != EINTR) {
                ::close(fd_);
                fd_ = -1;
                return;
            }
        }
    }

    ~ClipboardLockGuard() {
        if (fd_ != -1) {
            ::flock(fd_, LOCK_UN);
            ::close(fd_);
        }
    }

    ClipboardLockGuard(const ClipboardLockGuard&) = delete;
    ClipboardLockGuard& operator=(const ClipboardLockGuard&) = delete;

private:
    int fd_ = -1;
};

#endif // _WIN32
