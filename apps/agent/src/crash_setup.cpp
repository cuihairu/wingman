#include "wingman/runtime/crash_setup.hpp"

#include <spdlog/spdlog.h>

#ifdef WINGMAN_HAS_CRASHPAD
#include "wingman/crash/crash.hpp"
#include "wingman/platform/app_paths.hpp"
#include "wingman/version.hpp"

#include <filesystem>
#endif

namespace wingman::runtime {

void setupCrashReporting(const char* argv0) {
#ifdef WINGMAN_HAS_CRASHPAD
    namespace fs = std::filesystem;

    crash::CrashpadConfig config;
    // The handler ships in the same directory as this executable (copied to
    // the output directory by a POST_BUILD copy at build time); when invoked
    // via PATH, argv[0] carries no directory, so resolution falls back to the
    // current working directory — StartHandler reports the error and takes
    // the degraded path.
    config.handlerPath =
        (argv0 && *argv0 ? fs::absolute(argv0).parent_path() : fs::path("."))
        / "crashpad_handler";
    config.databaseDir = platform::appDataDir() / "crashes";
    config.annotations = {
        {"version", WINGMAN_VERSION_FULL},
        {"platform", platform::platformName()},
        {"argv0", argv0 ? argv0 : ""},
    };

    if (crash::initialize(config)) {
        spdlog::info("Crash reporting enabled: handler={}, database={}",
                     config.handlerPath.string(), config.databaseDir.string());
    } else {
        spdlog::warn("Crash reporting disabled: initialization failed (handler={}, database={})",
                     config.handlerPath.string(), config.databaseDir.string());
    }

    // Bring "crashed last time" into the regular log stream: enumerate
    // leftover reports from the previous run at startup.
    for (const auto& report : crash::pendingReports(config.databaseDir)) {
        spdlog::warn("Pending crash report from previous run: {}", report.string());
    }
#endif
}

} // namespace wingman::runtime
