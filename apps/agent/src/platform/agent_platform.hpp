// Agent platform-identity thin layer: executable name / process scan name /
// stub candidate paths differ per platform (Windows adds an .exe suffix; the MSVC
// build tree's stub has multiple Release/Debug configuration directories).
// Platform branches are converged by CMake at directory-level source selection
// (platform/win/ vs platform/posix/); this header and its call sites stay free
// of platform macros (thin-layer discipline, see
// docs/platform-abstraction-design.md §8).
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace wingman::runtime::platform {

// Process scan-name list (the lookup basis for the stop/status commands)
std::vector<std::string> agentProcessNames();

// Stub executable candidate paths for the build command (ordered by priority)
std::vector<std::filesystem::path> stubCandidatePaths();

// Embedded resource (PE RCDATA) probing: Windows FindResource/SizeofResource;
// non-Windows has no embedded resources and always reports exists=false
struct EmbeddedResourceProbe {
    bool exists = false;
    uint32_t size = 0;
};
EmbeddedResourceProbe probeEmbeddedResource();

// Read embedded resource bytes; returns empty when there is no resource or on read failure
std::vector<uint8_t> readEmbeddedResource();

// Absolute path of the executable file (including the file name); returns an empty string on resolution failure
std::string executablePath();

// PE resource writing (BeginUpdateResource/UpdateResource): Windows-only;
// non-Windows has no equivalent and fails explicitly returning false (never
// silently produces an artifact without the script embedded)
bool updatePeResource(const std::string& outputPath, const std::vector<uint8_t>& resourceData);

// PE icon replacement: Windows-only; non-Windows skips (returns true)
bool replacePeIcon(const std::string& outputPath, const std::string& iconPath);

// PE version-info writing (VS_VERSIONINFO): Windows-only; non-Windows skips (returns true)
bool setPeVersionInfo(const std::string& outputPath,
                      const std::string& appName,
                      const std::string& appVersion);

} // namespace wingman::runtime::platform
