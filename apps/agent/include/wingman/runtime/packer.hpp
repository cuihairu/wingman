#pragma once

#include <string>
#include <vector>
#include <memory>

namespace wingman::runtime {

/// Packing options
struct PackerOptions {
    std::string scriptPath;      // main script path
    std::string outputPath;      // output EXE path
    std::string iconPath;        // icon path (optional)
    std::string stubPath;        // stub executable path (wingman-client.exe)
    // The default still produces an unencrypted resource: encryption needs a password, and a
    // password cannot appear out of thin air at runtime, so "encrypt on pack" must be an
    // explicit choice (encrypt=true with a non-empty password).
    bool encrypt = false;        // whether to encrypt (when true, password must be non-empty or build fails)
    bool compress = true;        // whether to compress
    std::string password;        // encryption password (used only when encrypt=true; never written to disk or into the artifact)
    std::string appName = "Wingman App";  // application name
    std::string appVersion = "1.0.0";     // application version
};

/// Packing result
struct PackerResult {
    bool success = false;
    std::string message;
    std::string outputPath;
};

/// EXE packer
/// Embeds a Lua script into an EXE, producing a standalone executable
class Packer {
public:
    Packer(const PackerOptions& options);
    ~Packer();

    /// Run the packing
    PackerResult build();

    /// Build the packed resource byte stream (PACK_HEADER + payload); no disk writes, no PE dependency.
    ///
    /// build()'s PE embedding just stuffs this byte stream into an RCDATA resource; it is split
    /// out so that (1) the "pack → load" round trip is testable and runnable on non-Windows
    /// (PE writing itself is Windows-only), and (2) the write side and the read side share the
    /// same byte semantics (format defined in resource_pack.hpp).
    /// Plaintext (unencrypted) artifacts are also written with the current version; see the
    /// version semantics notes in resource_pack.hpp.
    ///
    /// @param scriptData raw script bytes (dataHash is computed over them; payload transform order compress → encrypt)
    /// @param encrypt    whether to encrypt; password must be non-empty when true
    /// @param password   encryption password (key derived via PBKDF2, never written into the artifact)
    /// @throws std::runtime_error empty encryption password, or crypto parameter/key derivation failure
    static std::vector<uint8_t> buildResourceBytes(const std::vector<uint8_t>& scriptData,
                                                   bool encrypt,
                                                   bool compress,
                                                   const std::string& password);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;

    // Internal helper methods
    std::vector<uint8_t> processScript();
    std::vector<uint8_t> compileToBytecode(const std::string& source);
    bool copyStub();
    bool embedResource(const std::vector<uint8_t>& data);
    bool replaceIcon();
    bool setVersionInfo();
};

} // namespace wingman::runtime
