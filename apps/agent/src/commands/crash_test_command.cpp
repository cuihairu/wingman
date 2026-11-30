#include "wingman/runtime/commands/crash_test_command.hpp"

#include <spdlog/spdlog.h>

#ifdef WINGMAN_HAS_CRASHPAD
#include "wingman/crash/crash.hpp"
#endif

namespace wingman::runtime::commands {

int crashTestCommand() {
#ifdef WINGMAN_HAS_CRASHPAD
    spdlog::warn("crash-test: intentionally dereferencing null pointer to verify crash capture");
    // The on-disk sink gets no chance to flush at the crash instant; flush logs explicitly first
    spdlog::default_logger()->flush();
    crash::testCrashNullPointer();  // [[noreturn]]
#else
    spdlog::error("crash-test: this build has no Crashpad support (WINGMAN_ENABLE_CRASHPAD=OFF)");
#endif
    return 1;
}

} // namespace wingman::runtime::commands
