// Linux posix_process full-stack integration test: real fork/exec and /proc traversal (no mocks).
// A sleep process is the controlled child; both SIGTERM and SIGKILL termination paths are verified by reaping.
// Lines inside the forked child (the _exit after execvp) do not write gcov data, so are structurally
// uncoverable; the fork failure branch (pid==-1) cannot be injected in a test — neither is forced.
#ifdef __linux__

#include <gtest/gtest.h>
#include "wingman/process.hpp"

#include <chrono>
#include <thread>

using wingman::Process;
using wingman::ProcessId;

namespace {

// Starts a sleep child and guarantees it is reaped when the test ends (no leaks into parallel cases)
class SleepChild {
public:
    explicit SleepChild(int seconds) {
        pid_ = Process::start("/bin/sleep", std::to_string(seconds));
    }
    ~SleepChild() {
        if (pid_ > 0 && Process::exists(pid_)) {
            Process::terminate(pid_, true);
            Process::wait(pid_, 3000);
        }
    }
    SleepChild(const SleepChild&) = delete;
    SleepChild& operator=(const SleepChild&) = delete;
    ProcessId pid() const { return pid_; }
private:
    ProcessId pid_ = 0;
};

} // namespace

TEST(PosixProcessTest, StartWaitExitLifecycle) {
    SleepChild child(1);
    ASSERT_GT(child.pid(), 0);

    EXPECT_TRUE(Process::exists(child.pid()));
    // fork returning ≠ exec done: comm changes from core_tests to sleep with a window, so poll
    std::string name;
    for (int i = 0; i < 30; ++i) {
        name = Process::getName(child.pid());
        if (name == "sleep") break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT_EQ(name, "sleep");
    EXPECT_FALSE(Process::getPath(child.pid()).empty());

    // Natural exit (timeoutMs>0 polling branch + WIFEXITED)
    EXPECT_TRUE(Process::wait(child.pid(), 5000));
    // waitpid already reaped it → kill(pid,0) yields ESRCH
    EXPECT_FALSE(Process::exists(child.pid()));
}

TEST(PosixProcessTest, WaitTimeoutThenTerminate) {
    SleepChild child(30);
    ASSERT_GT(child.pid(), 0);

    // sleep will not exit within 100ms → timeout branch
    EXPECT_FALSE(Process::wait(child.pid(), 100));

    // SIGTERM graceful termination
    EXPECT_TRUE(Process::terminate(child.pid(), false));
    EXPECT_TRUE(Process::wait(child.pid(), 3000));

    // SIGKILL forced-kill path
    SleepChild child2(30);
    ASSERT_GT(child2.pid(), 0);
    EXPECT_TRUE(Process::terminate(child2.pid(), true));
    EXPECT_TRUE(Process::wait(child2.pid(), 3000));
}

TEST(PosixProcessTest, InvalidPidBranches) {
    // Nonexistent pid: kill yields ESRCH
    EXPECT_FALSE(Process::terminate(999999, false));
    EXPECT_FALSE(Process::exists(999999));

    // waitpid returns -1 for a non-child → wait's result==-1 branch
    EXPECT_FALSE(Process::wait(Process::getCurrentId(), 50));

    // Timeout polling for a nonexistent pid: waitpid -1 → false
    EXPECT_FALSE(Process::wait(999999, 150));
}

TEST(PosixProcessTest, StartInvalidProgramExitsImmediately) {
    // The execvp-failed child _exit(1)s: start still returns a valid pid, and wait observes the exit
    ProcessId pid = Process::start("/nonexistent/wingman-program");
    ASSERT_GT(pid, 0);
    EXPECT_TRUE(Process::wait(pid, 3000));
}

TEST(PosixProcessTest, FindAndEnumerate) {
    SleepChild child(3);
    ASSERT_GT(child.pid(), 0);
    // comm readiness during the /proc scan may lag slightly behind fork's return, so poll
    bool found = false;
    for (int i = 0; i < 30 && !found; ++i) {
        for (auto pid : Process::findAll("sleep")) {
            if (pid == child.pid()) { found = true; break; }
        }
        if (!found) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT_TRUE(found);
    EXPECT_EQ(Process::find("no-such-wm-process-xyz"), 0);

    // enumerate includes the test process itself
    const auto self = Process::getCurrentId();
    bool selfFound = false;
    for (const auto& info : Process::enumerate()) {
        if (info.pid == self) {
            selfFound = true;
            EXPECT_EQ(info.name, Process::getName(self));
        }
    }
    EXPECT_TRUE(selfFound);
}

TEST(PosixProcessTest, WaitForNamePolling) {
    const std::string selfName = Process::getName(Process::getCurrentId());
    ASSERT_FALSE(selfName.empty());

    // waitFor on self: hits immediately
    EXPECT_TRUE(Process::waitFor(selfName, 2000));
    // waitFor on a nonexistent name: poll until timeout
    EXPECT_FALSE(Process::waitFor("no-such-wm-process-xyz", 200));
    // waitExit on a nonexistent name: immediately true
    EXPECT_TRUE(Process::waitExit("no-such-wm-process-xyz", 200));
    // waitExit on self: poll until timeout (process still alive)
    EXPECT_FALSE(Process::waitExit(selfName, 200));
}

// ========== Batch-11 top-ups: infinite wait and empty name/path for an unknown pid ==========

TEST(PosixProcessTest, WaitForeverBlocksUntilExit) {
    // timeoutMs<=0 takes the blocking waitpid path (lines 250-251): the child exits naturally after 2s
    SleepChild child(2);
    EXPECT_TRUE(Process::wait(child.pid(), 0));
    EXPECT_FALSE(Process::exists(child.pid()));
}

TEST(PosixProcessTest, UnknownPidNameAndPathAreEmpty) {
    // /proc/<dead>/comm cannot be opened → empty (lines 271-272); readlink fails → empty (line 309)
    EXPECT_EQ(Process::getName(999999), "");
    EXPECT_EQ(Process::getPath(999999), "");
}

#endif // __linux__
