// Clipboard platform-chain fault-injection coverage: gaps in clipboard.cpp /
// x11_clipboard.cpp.
//
// X11Clipboard's fork+xclip chain has three parent-side degradation paths,
// previously never touched:
// (1) initialization failure (bad DISPLAY: the factory returns an instance
//     regardless of initialize success; an uninitialized instance's whole
//     interface must follow the degradation contract — writes false /
//     reads empty / isEmpty true);
// (2) pipe() EMFILE (fd-table exhaustion injection — setText/getText degrade
//     gracefully to false/empty, no crash);
// (3) fork() EAGAIN (RLIMIT_NPROC counts per uid, injected here; a probe
//     process confirms the precondition holds).
// Whenever an injection precondition does not hold (shared-machine
// interference), GTEST_SKIP — do not report false code failures.
//
// Registered as not coverable (see this round's CHANGELOG entry): the child
// branches (close/dup2/devnull/execlp/_exit) are structurally invisible to
// gcov — exec replaces the process image and _exit skips gcov flushing;
// NullClipboard in clipboard.cpp (the factory's null fallback) is unreachable
// on all platforms (the factory always returns an instance).
//
// Compiled on Linux only (x11_clipboard.cpp is only built for Linux); test
// semantics unchanged without X (the bad-DISPLAY injection never needed a real
// X; the fd/fork injections go through the initialized singleton, not X).
// Cross-process clipboard lock: this file's tests all sit on fork-failure /
// early-return paths and never actually touch the selection, but a setText
// under a failed fork injection could theoretically have the injection miss
// and succeed, forking an xclip — hold the lock uniformly per discipline.
#if defined(__linux__)

#include <gtest/gtest.h>

#include "wingman/clipboard.hpp"
#include "wingman/platform/iclipboard.hpp"
#include "clipboard_lock_guard.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

// Direct factory declaration (same as clipboard.cpp; gcc defines `linux` as 1
// on Linux, so undo it first)
#undef linux
namespace wingman::platform::linux {
std::unique_ptr<IClipboard> createX11Clipboard();
}

namespace {

// RAII for bad-DISPLAY injection: destructor restores the original value
// (removes it if the environment had no DISPLAY)
class DisplayOverride {
public:
    explicit DisplayOverride(const char* value) {
        const char* old = ::getenv("DISPLAY");
        hadOld_ = old != nullptr;
        if (hadOld_) old_.assign(old);
        ::setenv("DISPLAY", value, 1);
    }
    ~DisplayOverride() {
        if (hadOld_) ::setenv("DISPLAY", old_.c_str(), 1);
        else ::unsetenv("DISPLAY");
    }
    DisplayOverride(const DisplayOverride&) = delete;
    DisplayOverride& operator=(const DisplayOverride&) = delete;

private:
    bool hadOld_ = false;
    std::string old_;
};

// RAII for filling the fd table: first push the soft limit down to "current
// usage + small headroom", then fill one by one — the default soft limit is
// often millions, so opening them one by one directly takes a second-scale
// window (measured 1.4s in a full run); after capping, the whole injection
// window is millisecond-scale and the race window where concurrent fd releases
// break the injection shrinks accordingly.
// Destructor closes all held fds + restores the original limit.
class FdTableFiller {
public:
    FdTableFiller() {
        if (::getrlimit(RLIMIT_NOFILE, &saved_) != 0) return;
        const long inUse = countOpenFds();
        if (inUse < 0) return;
        const rlim_t cap = static_cast<rlim_t>(inUse) + 4;  // pipe needs 2, headroom of 4
        if (cap > saved_.rlim_max) return;                  // limit cannot be pushed down (rare) -> precondition probe is the backstop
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

    // Injection precondition: pipe still fails right now (a concurrent fd
    // release would break the injection; the caller skips in that case)
    bool pipeStillFails() {
        int probe[2];
        if (::pipe(probe) == -1) return true;
        ::close(probe[0]);
        ::close(probe[1]);
        return false;
    }

private:
    // The /proc/self/fd count includes ".", "..", and this scan's own DIR fd —
    // an over-count is harmless: the cap becomes slightly larger, holding only
    // a few extra fds, and the fill-to-exhaustion semantics are unchanged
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

// Number of existing processes for this uid (RLIMIT_NPROC counts per uid, so
// anchor on the uid-wide total)
long countUidProcesses() {
    const uid_t self = ::getuid();
    long count = 0;
    DIR* proc = ::opendir("/proc");
    if (!proc) return -1;
    while (dirent* entry = ::readdir(proc)) {
        // Only numeric directories (processes)
        if (entry->d_name[0] < '0' || entry->d_name[0] > '9') continue;
        std::ifstream status(std::string("/proc/") + entry->d_name + "/status");
        std::string line;
        while (std::getline(status, line)) {
            if (line.compare(0, 4, "Uid:") != 0) continue;
            // "Uid:\t<real>\t<effective>\t..." — count on a real-uid match
            const size_t first = line.find_first_of("0123456789");
            if (first != std::string::npos &&
                static_cast<uid_t>(std::strtol(line.c_str() + first, nullptr, 10)) == self) {
                ++count;
            }
            break;
        }
    }
    ::closedir(proc);
    return count;
}

// RAII for the RLIMIT_NPROC cap: destructor restores
class NprocCap {
public:
    NprocCap() = default;
    bool apply(long processes) {
        if (::getrlimit(RLIMIT_NPROC, &saved_) != 0) return false;
        capped_ = rlimit{static_cast<rlim_t>(processes), saved_.rlim_max};
        if (::setrlimit(RLIMIT_NPROC, &capped_) != 0) return false;
        applied_ = true;
        return true;
    }
    // Restore only after a successful apply — when apply was not done, saved_ is
    // untrustworthy; never write garbage into the limit
    ~NprocCap() {
        if (applied_) ::setrlimit(RLIMIT_NPROC, &saved_);
    }
    NprocCap(const NprocCap&) = delete;
    NprocCap& operator=(const NprocCap&) = delete;

    // Injection precondition: fork in this process actually returns EAGAIN right
    // now (not true anymore if the uid process count has fallen back)
    bool forkStillFails() {
        const pid_t pid = ::fork();
        if (pid == -1) return true;  // EAGAIN (or other failure): injection still effective
        if (pid == 0) ::_exit(0);    // probe child: exit immediately
        int status = 0;
        ::waitpid(pid, &status, 0);
        return false;                // fork succeeded -> injection broken
    }

private:
    bool applied_ = false;
    rlimit saved_{};
    rlimit capped_{};
};

} // namespace

// (1) Initialization failure: with a bad DISPLAY the factory returns an
// uninitialized instance and the whole interface follows the degradation
// contract. Also covers x11_clipboard.cpp's initialize-failure branch
// (openX11Display retries exhausted -> spdlog error -> return false).
TEST(ClipboardBackendFaultTest, UninitializedBackendDegradesByContract) {
    DisplayOverride brokenDisplay(":9999");  // non-existent display number
    auto backend = wingman::platform::linux::createX11Clipboard();
    ASSERT_NE(backend, nullptr);  // the factory returns an instance regardless of initialize success

    // Backend metadata faithfully reports the uninitialized state
    EXPECT_FALSE(backend->getBackendInfo().isInitialized);
    EXPECT_EQ(backend->getBackendName(), "X11/xclip");

    // Write operations are always false
    EXPECT_FALSE(backend->setText("x"));
    EXPECT_FALSE(backend->setHTML("<b>x</b>"));
    EXPECT_FALSE(backend->setImage({1, 2, 3, 4}, 1, 1));
    EXPECT_FALSE(backend->setFiles({"/tmp/wingman-fault.txt"}));  // non-empty list passes the empty check, still false

    // Read operations are always empty
    EXPECT_EQ(backend->getText(), "");
    EXPECT_FALSE(backend->hasText());
    EXPECT_EQ(backend->getHTML(), "");
    EXPECT_FALSE(backend->hasHTML());
    EXPECT_TRUE(backend->getImage(nullptr, nullptr).empty());
    EXPECT_FALSE(backend->hasImage());
    EXPECT_TRUE(backend->getFiles().empty());
    EXPECT_FALSE(backend->hasFiles());
    EXPECT_TRUE(backend->getAvailableFormats().empty());

    // Void operations do not crash; isEmpty is true under the degradation
    // semantics when uninitialized
    backend->clear();
    EXPECT_TRUE(backend->isEmpty());
}

// (2) pipe() EMFILE: with the fd table filled, setText/getText must fail
// gracefully (false / empty), covering both pipe-failure defense branches in
// x11_clipboard.cpp
TEST(ClipboardBackendFaultTest, PipeExhaustionFailsGracefully) {
    ClipboardLockGuard lock;  // when the injection breaks, setText may take the success path and fork xclip
    FdTableFiller filler;
    if (!filler.pipeStillFails()) {
        GTEST_SKIP() << "fd injection precondition not met (pipe still usable after fill) — environment interference, not a code failure";
    }

    EXPECT_FALSE(wingman::Clipboard::setText("wingman-fd-exhausted"));
    if (filler.pipeStillFails()) {  // re-check that the injection still holds when setText unexpectedly succeeded
        EXPECT_EQ(wingman::Clipboard::getText(), "");
    }
}

// (3) fork() EAGAIN: after RLIMIT_NPROC is pushed down to this uid's current
// process count, fork fails; setText/getText close both pipe ends and return
// gracefully, covering both fork-failure defense branches
TEST(ClipboardBackendFaultTest, ForkFailureFailsGracefully) {
    ClipboardLockGuard lock;  // same as above: discipline for the broken-injection path
    const long processes = countUidProcesses();
    if (processes <= 0) {
        GTEST_SKIP() << "cannot count uid processes (/proc unreadable) — skipping injection";
    }
    NprocCap cap;
    if (!cap.apply(processes)) {
        GTEST_SKIP() << "setrlimit(RLIMIT_NPROC) unavailable (container/permissions) — skipping injection";
    }
    if (!cap.forkStillFails()) {
        GTEST_SKIP() << "fork injection precondition not met (uid process count fell back) — environment interference, not a code failure";
    }

    EXPECT_FALSE(wingman::Clipboard::setText("wingman-fork-capped"));
    if (cap.forkStillFails()) {
        EXPECT_EQ(wingman::Clipboard::getText(), "");
    }
}

#endif // __linux__
