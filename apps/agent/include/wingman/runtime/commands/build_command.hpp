#pragma once

#include <string>

namespace wingman::runtime::commands {

struct BuildOptions {
    std::string scriptPath;
    std::string outputPath;
    std::string iconPath;
    // Keep in sync with PackerOptions: by default produce a resource that ResourceLoader can load directly without a password.
    bool encrypt = false;
    bool compress = true;
    std::string password;  // Encryption password; only required when encrypt=true (packing is refused if missing)
};

/// Build a standalone executable
/// @param options Build options
/// @return Exit code
int buildCommand(const BuildOptions& options);

} // namespace wingman::runtime::commands
