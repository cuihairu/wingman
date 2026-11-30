// POSIX implementation (Linux/macOS): no .exe suffix, CMake single-configuration build tree layout
#include "platform/agent_platform.hpp"

#include <spdlog/spdlog.h>
#include <limits.h>
#include <unistd.h>

namespace wingman::runtime::platform {

std::vector<std::string> agentProcessNames() {
    // Two identically named entries retained to keep the historical scan behavior (carried over verbatim from the original #else array)
    return {
        "wingman-agent",
        "wingman-agent",
    };
}

std::vector<std::filesystem::path> stubCandidatePaths() {
    constexpr const char* stubName = "wingman-agent";
    return {
        std::filesystem::path(stubName),
        std::filesystem::path("build/apps/agent") / stubName,
        std::filesystem::path("../build/apps/agent") / stubName,
    };
}

EmbeddedResourceProbe probeEmbeddedResource() {
    // POSIX has no PE embedded-resource container, so there are never any resources
    return {};
}

std::vector<uint8_t> readEmbeddedResource() {
    return {};
}

std::string executablePath() {
    char path[PATH_MAX];
    ssize_t count = readlink("/proc/self/exe", path, PATH_MAX);
    if (count != -1) {
        return std::string(path, count);
    }
    return {};
}

bool updatePeResource(const std::string& /*outputPath*/,
                      const std::vector<uint8_t>& /*resourceData*/) {
    // PE resource writing (BeginUpdateResource/UpdateResource) has no non-Windows counterpart:
    // producing a distributable self-contained executable on the ELF side would require a separate container scheme;
    // until that is implemented, fail explicitly rather than silently writing an artifact that "looks successful but
    // has no embedded script".
    spdlog::error("Resource update not supported on this platform");
    return false;
}

bool replacePeIcon(const std::string& /*outputPath*/, const std::string& /*iconPath*/) {
    spdlog::warn("Icon replacement not supported on this platform");
    return true;
}

bool setPeVersionInfo(const std::string& /*outputPath*/,
                      const std::string& /*appName*/,
                      const std::string& /*appVersion*/) {
    spdlog::warn("Version info not supported on this platform");
    return true;
}

} // namespace wingman::runtime::platform
