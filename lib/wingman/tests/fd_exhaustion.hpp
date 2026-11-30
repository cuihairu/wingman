// fd exhaustion fault injection (RLIMIT_NOFILE lowering + table fill) for reuse
// by POSIX platform tests.
// Same discipline as clipboard_fault_coverage_test: the limit is lowered based
// on the current in-use fd count (filling the default million-fd budget one by
// one takes seconds). Whenever the precondition probe fails (socket() still
// succeeds) the caller must GTEST_SKIP rather than report a code failure; the
// RAII destructor restores the limit and releases the held fds.
// Injection semantics are "process-wide fd table full": a concurrent thread
// releasing fds breaks the injection, cross-thread injection is unreliable,
// so only use it on the same synchronous path as the trigger.
#pragma once

#include <dirent.h>
#include <fcntl.h>
#include <sys/resource.h>
#include <unistd.h>

#include <vector>

namespace wingman::testutils {

class FdTableFiller {
public:
    FdTableFiller() {
        if (::getrlimit(RLIMIT_NOFILE, &saved_) != 0) return;
        const long inUse = countOpenFds();
        if (inUse < 0) return;
        const rlim_t cap = static_cast<rlim_t>(inUse) + 4;  // probe/guard margin
        if (cap > saved_.rlim_max) return;                  // limit cannot be lowered (rare) -> precondition probe is the fallback
        const rlimit capped{cap, saved_.rlim_max};
        if (::setrlimit(RLIMIT_NOFILE, &capped) != 0) return;
        applied_ = true;
        int fd;
        while ((fd = ::open("/dev/null", O_RDONLY)) != -1) held_.push_back(fd);
    }
    ~FdTableFiller() {
        for (int fd : held_) ::close(fd);
        if (applied_) ::setrlimit(RLIMIT_NOFILE, &saved_);
    }
    FdTableFiller(const FdTableFiller&) = delete;
    FdTableFiller& operator=(const FdTableFiller&) = delete;

    // Injection precondition: opening a new socket must still fail right now
    // (concurrent fd release would break the injection)
    bool socketStillFails(int domain = AF_UNIX, int type = SOCK_STREAM) {
        const int probe = ::socket(domain, type, 0);
        if (probe == -1) return true;
        ::close(probe);
        return false;
    }

private:
    // /proc/self/fd counting includes "." and ".." and the DIR fd doing the
    // scan — an overcount is harmless, the cap just holds a few extra fds and
    // the fill semantics are unchanged
    static long countOpenFds() {
        DIR* dir = ::opendir("/proc/self/fd");
        if (!dir) return -1;
        long count = 0;
        while (::readdir(dir) != nullptr) ++count;
        ::closedir(dir);
        return count;
    }

    bool applied_ = false;
    rlimit saved_{};
    std::vector<int> held_;
};

} // namespace wingman::testutils
