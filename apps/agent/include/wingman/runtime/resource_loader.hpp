#pragma once

#include <string>
#include <vector>
#include <optional>
#include <functional>
#include <memory>

namespace wingman::runtime {

/// Resource information
struct ResourceInfo {
    bool exists = false;
    uint32_t version = 0;
    uint64_t originalSize = 0;
    uint64_t compressedSize = 0;
    bool encrypted = false;
    bool compressed = false;
};

/// Loaded script data
struct LoadedScript {
    std::vector<uint8_t> data;
    std::string name;
    bool isBytecode = false;
};

/// Resource loader
/// Loads scripts embedded in PE resources
class ResourceLoader {
public:
    /// Callback invoked with the failure reason (declared first: the member
    /// function signatures and default arguments below use it)
    using ErrorCallback = std::function<void(const std::string&)>;

    ResourceLoader();
    ~ResourceLoader();

    /// Check whether an embedded script is present
    bool hasEmbeddedScript() const;

    /// Get resource information
    ResourceInfo getResourceInfo() const;

    /// Load the embedded script
    /// @param password Decryption password; required for encrypted resources,
    ///        otherwise loading fails
    /// @return The loaded script, or nullopt on failure
    std::optional<LoadedScript> loadScript(const std::string& password = "");

    /// Load a script from packed resource bytes (bypassing the PE container)
    ///
    /// Shares the same parse/decompress/decrypt/verify implementation with
    /// loadScript(); the only difference is where the bytes come from:
    /// PE resource reading is Windows-only (FindResource/LoadResource), so
    /// exposing this implementation lets the round-trip and "wrong password
    /// must fail" cases on non-Windows run the production implementation
    /// itself instead of a duplicated copy.
    ///
    /// @param resourceData Full resource produced by Packer::buildResourceBytes() (header + payload)
    /// @param password     Decryption password; required for encrypted resources, otherwise fails
    /// @param errorCallback Optional; receives the same reason text as loadScript on failure
    static std::optional<LoadedScript> loadScriptFromBytes(const std::vector<uint8_t>& resourceData,
                                                           const std::string& password = "",
                                                           ErrorCallback errorCallback = nullptr);

    /// Get the executable path
    static std::string getExecutablePath();

    /// Set the error callback
    void setErrorCallback(ErrorCallback callback);

    /// Detect the Lua bytecode signature
    /// Lua 5.x chunks start with ESC 'L' 'u' 'a' (the 5th byte is the version,
    /// e.g. 0x54 = 5.4); LuaJIT bytecode starts with ESC 'L' 'J'
    static bool looksLikeLuaBytecode(const std::vector<uint8_t>& data);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
    ErrorCallback errorCallback_;
};

} // namespace wingman::runtime
