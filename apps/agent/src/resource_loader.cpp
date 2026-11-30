#include "wingman/runtime/resource_loader.hpp"
#include "wingman/runtime/resource_pack.hpp"
#include "platform/agent_platform.hpp"
#include <spdlog/spdlog.h>
#include <cstring>
#include <stdexcept>
#include <string>

namespace wingman::runtime {

// ========== ResourceLoader implementation ==========

namespace {

/// Simplified decompression (inverse of the packer-side compressPayload)
std::vector<uint8_t> decompressPayload(const std::vector<uint8_t>& compressed) {
    std::vector<uint8_t> decompressed;
    size_t i = 0;

    while (i < compressed.size()) {
        uint8_t header = compressed[i++];

        if (header & 0x80) {
            // repeat reference
            size_t offset = header & 0x7F;
            size_t count = compressed[i++];

            for (size_t j = 0; j < count; j++) {
                if (decompressed.size() >= offset) {
                    decompressed.push_back(decompressed[decompressed.size() - offset]);
                }
            }
        } else {
            // raw bytes
            size_t count = header;
            for (size_t j = 0; j < count && i < compressed.size(); j++) {
                decompressed.push_back(compressed[i++]);
            }
        }
    }

    spdlog::debug("Decompressed: {} -> {} bytes", compressed.size(), decompressed.size());
    return decompressed;
}

} // namespace

class ResourceLoader::Impl {
public:
    std::string executablePath;
    ResourceInfo resourceInfo;

    // Detect the embedded resource (probing lives in the thin platform layer; logging stays in this facade)
    bool detectResource() {
        const platform::EmbeddedResourceProbe probe = platform::probeEmbeddedResource();
        if (!probe.exists) {
            spdlog::debug("No embedded script resource found");
            return false;
        }

        if (probe.size < sizeof(PACK_HEADER)) {
            spdlog::warn("Resource too small to be valid");
            return false;
        }

        spdlog::debug("Found embedded resource: {} bytes", probe.size);
        resourceInfo.exists = true;
        return true;
    }

    // Read the resource data
    std::vector<uint8_t> readResourceData() {
        return platform::readEmbeddedResource();
    }
};

// ========== Load core (shared by PE and in-memory byte streams) ==========

namespace {

/// Packed byte stream → plaintext script: parse the header, derive a key from the password,
/// decompress/decrypt, verify integrity.
///
/// This is the single implementation of the whole load chain. loadScript() (reads the PE
/// resource) and loadScriptFromBytes() (reads caller-provided bytes) differ only in where the
/// bytes come from; the rest of the logic is identical word for word — so the round-trip and
/// wrong-password cases that run on Linux/CI exercise the production path itself.
///
/// @param info filled in place during loading (version/sizes/flags/exists)
/// @throws std::runtime_error the failure reason is the message text, which the caller turns into an error callback
LoadedScript unpackResource(const std::vector<uint8_t>& resourceData,
                            const std::string& password,
                            ResourceInfo& info) {
    if (resourceData.size() < sizeof(PACK_HEADER)) {
        throw std::runtime_error("Resource data too small");
    }

    PACK_HEADER header;
    std::memcpy(&header, resourceData.data(), sizeof(PACK_HEADER));

    if (!hasPackMagic(header)) {
        throw std::runtime_error("Invalid resource magic number");
    }

    if (header.version < PACK_FORMAT_VERSION_LEGACY || header.version > PACK_FORMAT_VERSION) {
        // Explicitly reject unknown versions: parsing further would only misread a "newer
        // format" as "corrupt data"
        throw std::runtime_error("Unsupported pack format version " + std::to_string(header.version));
    }

    const bool encrypted = (header.flags & PACK_FLAG_ENCRYPTED) != 0;
    const bool compressed = (header.flags & PACK_FLAG_COMPRESSED) != 0;

    if (encrypted && header.version == PACK_FORMAT_VERSION_LEGACY) {
        // v1 encrypted packs are unrecoverable by construction: the key was a one-time key
        // randomly generated at pack time, and the header kept only sha256(key). Back then
        // Packer::build() also rejected encrypt outright, so no legitimate artifact contains
        // such a pack; actually encountering one means corruption or forgery, so there is no
        // "guess the key" fallback.
        throw std::runtime_error(
            "Legacy v1 encrypted pack is unrecoverable (no password-derived key); repack with --encrypt --password");
    }

    if (encrypted && password.empty()) {
        // loadScript()'s password parameter has the default value ""; forgetting to pass it
        // must be reported clearly here, rather than deriving a key from the empty password
        // and failing at the end under the guise of "corrupt data".
        throw std::runtime_error("Encrypted resource requires a password");
    }

    spdlog::info("Loading embedded script (v{}, {} bytes)", header.version, header.originalSize);

    std::vector<uint8_t> payload(resourceData.begin() + static_cast<long>(sizeof(PACK_HEADER)),
                                 resourceData.end());
    if (payload.size() != header.compressedSize) {
        throw std::runtime_error("Payload size mismatch: header declares " +
                                 std::to_string(header.compressedSize) + " bytes, resource has " +
                                 std::to_string(payload.size()));
    }

    // The packer's transform order is compress → encrypt, so here it must be decrypt → decompress
    if (encrypted) {
        PackCryptoParams params;
        if (!readPackCryptoParams(header, params)) {
            throw std::runtime_error("Invalid crypto parameters in pack header");
        }

        const std::vector<uint8_t> key = derivePackKey(password, params);
        if (!packKeyFingerprintMatches(header, key)) {
            // Only a fast pre-decryption check (yields a message that distinguishes a "wrong
            // password" from "corrupt data"); the real authentication boundary is the GCM tag below.
            throw std::runtime_error("Incorrect password");
        }

        payload = wingman::crypt::aesGcmDecrypt(key, packCryptoIv(params), payload);
    }

    if (compressed) {
        payload = decompressPayload(payload);
        spdlog::info("Decompressed to {} bytes", payload.size());
    }

    if (payload.size() != header.originalSize) {
        throw std::runtime_error("Decoded size mismatch: header declares " +
                                 std::to_string(header.originalSize) + " bytes, payload decodes to " +
                                 std::to_string(payload.size()));
    }

    // dataHash is defined over the original plaintext (see resource_pack.hpp), so it is verified
    // after decompress + decrypt. Unencrypted packs go through this too: on Linux this check used
    // to be an always-true stub and is now a real SHA-256.
    if (packHasDataHash(header)) {
        const std::vector<uint8_t> expected(header.dataHash, header.dataHash + sizeof(header.dataHash));
        if (sha256Bytes(payload) != expected) {
            throw std::runtime_error("Hash verification failed");
        }
    }

    info.exists = true;
    info.version = header.version;
    info.originalSize = header.originalSize;
    info.compressedSize = header.compressedSize;
    info.encrypted = encrypted;
    info.compressed = compressed;

    LoadedScript script;
    script.data = std::move(payload);
    script.name = "embedded";
    script.isBytecode = ResourceLoader::looksLikeLuaBytecode(script.data);

    spdlog::info("Script loaded successfully: {} bytes", script.data.size());
    return script;
}

} // namespace

// ========== ResourceLoader public interface ==========

ResourceLoader::ResourceLoader()
    : impl_(std::make_unique<Impl>())
{
    impl_->executablePath = getExecutablePath();
    impl_->detectResource();
}

ResourceLoader::~ResourceLoader() = default;

void ResourceLoader::setErrorCallback(ErrorCallback callback) {
    errorCallback_ = std::move(callback);
}

bool ResourceLoader::hasEmbeddedScript() const {
    return impl_->resourceInfo.exists;
}

ResourceInfo ResourceLoader::getResourceInfo() const {
    return impl_->resourceInfo;
}

std::optional<LoadedScript> ResourceLoader::loadScript(const std::string& password) {
    if (!hasEmbeddedScript()) {
        if (errorCallback_) {
            errorCallback_("No embedded script found");
        }
        return std::nullopt;
    }

    try {
        // Read the resource data (PE container → byte stream, then the same path as loadScriptFromBytes)
        std::vector<uint8_t> resourceData = impl_->readResourceData();
        if (resourceData.empty()) {
            if (errorCallback_) {
                errorCallback_("Failed to read resource data");
            }
            return std::nullopt;
        }

        return unpackResource(resourceData, password, impl_->resourceInfo);
    } catch (const std::exception& e) {
        if (errorCallback_) {
            errorCallback_(std::string("Failed to load script: ") + e.what());
        }
        return std::nullopt;
    }
}

std::optional<LoadedScript> ResourceLoader::loadScriptFromBytes(const std::vector<uint8_t>& resourceData,
                                                                const std::string& password,
                                                                ErrorCallback errorCallback) {
    try {
        ResourceInfo info;
        return unpackResource(resourceData, password, info);
    } catch (const std::exception& e) {
        if (errorCallback) {
            errorCallback(e.what());
        }
        return std::nullopt;
    }
}

bool ResourceLoader::looksLikeLuaBytecode(const std::vector<uint8_t>& data) {
    // Official Lua 5.x chunk signature: ESC 'L' 'u' 'a', followed by the version byte (e.g. 0x54 = 5.4)
    static constexpr uint8_t kLuaSignature[] = {0x1B, 'L', 'u', 'a'};
    // LuaJIT bytecode signature: ESC 'L' 'J'
    static constexpr uint8_t kLuaJitSignature[] = {0x1B, 'L', 'J'};

    if (data.size() < sizeof(kLuaSignature)) {
        return false;
    }
    if (std::memcmp(data.data(), kLuaSignature, sizeof(kLuaSignature)) == 0) {
        return true;
    }
    if (data.size() < sizeof(kLuaJitSignature)) {
        return false;
    }
    return std::memcmp(data.data(), kLuaJitSignature, sizeof(kLuaJitSignature)) == 0;
}

std::string ResourceLoader::getExecutablePath() {
    return platform::executablePath();
}

} // namespace wingman::runtime
