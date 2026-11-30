#include "wingman/crash/crash.hpp"

#include <base/files/file_path.h>
#include <client/crash_report_database.h>
#include <client/crashpad_client.h>
#include <client/settings.h>

#include <system_error>

namespace wingman::crash {
namespace {

// std::filesystem::path::native() is string on POSIX and wstring on Windows,
// matching base::FilePath's platform-native constructor argument; this avoids
// the narrowing encoding loss of string() on Windows. For the reverse
// direction, use FilePath::value().
base::FilePath toFilePath(const std::filesystem::path& path) {
    return base::FilePath(path.native());
}

} // namespace

bool initialize(const CrashpadConfig& config) {
    std::error_code ec;
    std::filesystem::create_directories(config.databaseDir, ec);
    if (ec) {
        return false;
    }

    // One of the two safeguards keeping upload off by default: explicitly
    // disabled at the database settings layer (the other is leaving uploadUrl
    // empty so no URL is passed). When a collector is deployed later, the
    // configuration enables both at once — they share one source.
    auto database = crashpad::CrashReportDatabase::Initialize(toFilePath(config.databaseDir));
    if (!database) {
        return false;
    }
    database->GetSettings()->SetUploadsEnabled(false);

    crashpad::CrashpadClient client;
    return client.StartHandler(
        toFilePath(config.handlerPath),
        toFilePath(config.databaseDir),
        toFilePath(config.databaseDir),  // metrics share the database directory (metadata file)
        config.uploadUrl,
        config.annotations,
        std::vector<std::string>{},
        /*restartable=*/true,
        /*asynchronous_start=*/false);
}

void testCrashNullPointer() {
    // volatile prevents the compiler from optimizing away the entire null
    // write; writing page 0 triggers SIGSEGV/an access violation on all
    // platforms. Acceptance assertions: scripts/verify-crashpad.sh.
    volatile int* nullAddress = nullptr;
    *nullAddress = 0x2a;
    __builtin_unreachable();
}

std::vector<std::filesystem::path> pendingReports(const std::filesystem::path& databaseDir) {
    std::vector<std::filesystem::path> paths;
    // Read-only enumeration: a missing database (first run) is not an error; return empty
    auto database =
        crashpad::CrashReportDatabase::InitializeWithoutCreating(toFilePath(databaseDir));
    if (!database) {
        return paths;
    }
    std::vector<crashpad::CrashReportDatabase::Report> reports;
    if (database->GetPendingReports(&reports) != crashpad::CrashReportDatabase::kNoError) {
        return paths;
    }
    paths.reserve(reports.size());
    for (const auto& report : reports) {
        paths.emplace_back(report.file_path.value());
    }
    return paths;
}

} // namespace wingman::crash
