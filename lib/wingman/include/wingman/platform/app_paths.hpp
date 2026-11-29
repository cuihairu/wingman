#pragma once

#include <filesystem>
#include <string>

namespace wingman::platform {

/// User-level application data directory (created if missing).
/// Win: %LOCALAPPDATA%\wingman; Linux: $XDG_DATA_HOME (must be absolute),
/// falling back to ~/.local/share/wingman when unset; macOS:
/// ~/Library/Application Support/wingman. Returns an empty path on failure;
/// callers degrade gracefully.
std::filesystem::path appDataDir();

/// Root of the roaming-level application data directory (no wingman segment,
/// not created).
/// Win: %APPDATA% (Roaming, cross-machine roaming data such as script
/// libraries); non-Windows keeps the historical convention
/// ~/.local/share. Returns an empty path on failure; callers degrade
/// gracefully.
std::filesystem::path roamingAppDataDir();

/// Directory containing the executable (parent of GetModuleFileNameA on
/// Win; non-Windows keeps the historical convention of returning the current
/// working directory). Returns an empty path on Win-side query failure;
/// callers degrade gracefully.
std::filesystem::path executableDir();

/// Short platform name (windows / linux / macos), used for self-describing
/// metadata such as crash annotations.
std::string platformName();

} // namespace wingman::platform
