#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace wingman::crash {

/// Crashpad capture configuration. Path derivation (handler next to the
/// binary, database under the app data directory) is the caller's
/// responsibility; this library stays free of platform macros.
struct CrashpadConfig {
    std::filesystem::path handlerPath;  ///< crashpad_handler executable
    std::filesystem::path databaseDir;  ///< dump database directory (created if absent)
    std::string uploadUrl;              ///< empty = no upload (off by default; the implementation also has a database-layer safeguard)
    std::map<std::string, std::string> annotations;  ///< self-describing annotations written into the dump
};

/// Starts crashpad capture (StartHandler + disabling upload at the database
/// layer). Returns false on failure; callers degrade to running without
/// capture.
bool initialize(const CrashpadConfig& config);

/// Deliberate null-pointer dereference (write to page 0 triggers SIGSEGV) —
/// for crash-capture acceptance only; does not return.
[[noreturn]] void testCrashNullPointer();

/// Enumerates paths of pending (left over from the previous run) crash
/// reports in the database. Returns empty if the database does not exist or
/// the query fails.
std::vector<std::filesystem::path> pendingReports(const std::filesystem::path& databaseDir);

} // namespace wingman::crash
