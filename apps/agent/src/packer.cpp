#include "wingman/runtime/packer.hpp"
#include "wingman/runtime/resource_pack.hpp"
#include "platform/agent_platform.hpp"
#include <spdlog/spdlog.h>
#include <algorithm>  // std::min (explicit include, not relying on a transitive one)
#include <fstream>
#include <sstream>
#include <cstring>
#include <filesystem>

#ifdef WINGMAN_HAS_LUA
#include <sol/sol.hpp>
#endif

namespace wingman::runtime {

// ========== Resource type definitions ==========
constexpr const char* WM_SCRIPT_RESOURCE = "WM_SCRIPT";
constexpr const char* WM_MANIFEST_RESOURCE = "WM_MANIFEST";

namespace {

/// Simplified LZ compression (LZ4-style, not strictly compatible); inverse of the
/// decompressor in resource_loader.cpp.
/// Returns the input unchanged when compression saves no bytes — the caller decides
/// whether to set PACK_FLAG_COMPRESSED based on whether the length got shorter.
std::vector<uint8_t> compressPayload(const std::vector<uint8_t>& data) {
    // Simple implementation: compress repeated sequences
    std::vector<uint8_t> compressed;
    size_t i = 0;

    while (i < data.size()) {
        // Find a repeated sequence
        size_t maxRepeat = 0;
        size_t repeatPos = 0;

        for (size_t j = 1; j < 128 && j <= i; j++) {
            size_t count = 0;
            while (i + count < data.size() && count < 127 &&
                   data[i - j] == data[i + count]) {
                count++;
            }
            if (count > maxRepeat) {
                maxRepeat = count;
                repeatPos = j;
            }
        }

        if (maxRepeat >= 4) {
            // Write a repeat reference
            compressed.push_back(0x80 | static_cast<uint8_t>(repeatPos));  // high bit marks a repeat
            compressed.push_back(static_cast<uint8_t>(maxRepeat));
            i += maxRepeat;
        } else {
            // Write raw bytes (up to 127 bytes)
            size_t literalCount = std::min(size_t(127), data.size() - i);
            compressed.push_back(static_cast<uint8_t>(literalCount));
            compressed.insert(compressed.end(), data.begin() + i, data.begin() + i + literalCount);
            i += literalCount;
        }
    }

    spdlog::debug("Compression: {} -> {} bytes", data.size(), compressed.size());
    return compressed.size() < data.size() ? compressed : data;
}

} // namespace

class Packer::Impl {
public:
    PackerOptions options;
};

// ========== Packer implementation ==========

Packer::Packer(const PackerOptions& options)
    : impl_(std::make_unique<Impl>())
{
    impl_->options = options;
}

Packer::~Packer() = default;

PackerResult Packer::build() {
    PackerResult result;
    result.outputPath = impl_->options.outputPath;

    auto cleanupPartialOutput = [&]() {
        std::error_code ec;
        std::filesystem::remove(impl_->options.outputPath, ec);
        if (ec) {
            spdlog::warn("Failed to remove partial output '{}': {}", impl_->options.outputPath, ec.message());
        }
    };

    try {
        spdlog::info("=== Wingman Packer ===");
        spdlog::info("Script: {}", impl_->options.scriptPath);
        spdlog::info("Output: {}", impl_->options.outputPath);
        // The password only takes part in key derivation: never logged, never written into the
        // artifact (the artifact carries only salt/IV and the key fingerprint)
        spdlog::info("Encrypt: {}", impl_->options.encrypt);
        spdlog::info("Compress: {}", impl_->options.compress);

        if (impl_->options.encrypt && impl_->options.password.empty()) {
            // An encrypted artifact without a password is a byte stream that can never be opened,
            // so hard-reject before doing any work (copying the stub).
            result.message = "Encryption requires a password: pass --password (or set WINGMAN_PACK_PASSWORD)";
            spdlog::error("{}", result.message);
            return result;
        }

        // 1. Read and process the script
        std::vector<uint8_t> scriptData = processScript();
        if (scriptData.empty()) {
            result.message = "Failed to read script file";
            return result;
        }

        // 2. Copy the stub executable
        if (!copyStub()) {
            result.message = "Failed to copy stub executable";
            return result;
        }

        // 3. Embed the resource
        if (!embedResource(scriptData)) {
            result.message = "Failed to embed script resource";
            cleanupPartialOutput();
            return result;
        }

        // 4. Replace the icon
        if (!replaceIcon()) {
            spdlog::warn("Icon replacement failed, continuing...");
        }

        result.success = true;
        result.message = "Build completed successfully";

        spdlog::info("=== Build Complete ===");
        spdlog::info("Output: {}", impl_->options.outputPath);
        spdlog::info("Size: {} KB", std::filesystem::file_size(impl_->options.outputPath) / 1024);

    } catch (const std::exception& e) {
        result.message = std::string("Build failed: ") + e.what();
        spdlog::error("{}", result.message);
        cleanupPartialOutput();
    }

    return result;
}

std::vector<uint8_t> Packer::processScript() {
    std::ifstream file(impl_->options.scriptPath, std::ios::binary);
    if (!file) {
        spdlog::error("Failed to open script: {}", impl_->options.scriptPath);
        return {};
    }

    std::vector<uint8_t> content((std::istreambuf_iterator<char>(file)),
                                 std::istreambuf_iterator<char>());
    file.close();

    spdlog::info("Script loaded: {} bytes", content.size());
    return content;
}

std::vector<uint8_t> Packer::compileToBytecode(const std::string& source) {
#ifdef WINGMAN_HAS_LUA
    // Use Lua C API to compile source to bytecode
    sol::state lua;
    // Load source without executing
    auto result = lua.load(source, "packed_script");
    if (!result.valid()) {
        sol::error err = result;
        spdlog::error("Failed to compile Lua script: {}", err.what());
        return std::vector<uint8_t>(source.begin(), source.end());
    }

    // Dump bytecode from the compiled function
    std::vector<uint8_t> bytecode;
    sol::protected_function fn = result;

    lua_State* L = lua.lua_state();
    // Push the function onto the stack
    fn.push(L);

    // Dump bytecode
    struct BytecodeWriter {
        std::vector<uint8_t>* output;
        BytecodeWriter(std::vector<uint8_t>* out) : output(out) {}
    };

    auto writer = [](lua_State* /*L*/, const void* data, size_t sz, void* ud) -> int {
        auto* writer = static_cast<BytecodeWriter*>(ud);
        const uint8_t* bytes = static_cast<const uint8_t*>(data);
        writer->output->insert(writer->output->end(), bytes, bytes + sz);
        return 0;
    };

    BytecodeWriter bw(&bytecode);
    if (lua_dump(L, writer, &bw, 0) != 0) {
        spdlog::error("Failed to dump Lua bytecode");
        lua_pop(L, 1);
        return std::vector<uint8_t>(source.begin(), source.end());
    }

    lua_pop(L, 1);
    spdlog::info("Compiled to Lua bytecode: {} bytes", bytecode.size());
    return bytecode;
#else
    spdlog::warn("Lua not available, using source code");
    return std::vector<uint8_t>(source.begin(), source.end());
#endif
}

std::vector<uint8_t> Packer::buildResourceBytes(const std::vector<uint8_t>& scriptData,
                                                bool encrypt,
                                                bool compress,
                                                const std::string& password) {
    PACK_HEADER header = {};
    setPackMagic(header);
    header.version = PACK_FORMAT_VERSION;
    header.flags = 0;
    header.originalSize = scriptData.size();  // always record the original size

    // dataHash must be computed over the original plaintext — encrypted/compressed bytes take
    // no part in the integrity definition
    const std::vector<uint8_t> hash = sha256Bytes(scriptData);
    std::memcpy(header.dataHash, hash.data(), std::min(hash.size(), sizeof(header.dataHash)));

    std::vector<uint8_t> payload = scriptData;

    // The transform order is compress → encrypt (read-side mirror: decrypt → decompress).
    // The other way around, ciphertext has no byte runs left to squeeze, compression would never
    // save bytes, and the "encrypt + compress" combination would silently degrade into
    // "encrypt only" (that was the order before v2, but build() rejected encrypt back then,
    // so no artifact depends on the old order). Compressing plaintext leaks only the weak
    // signal of "how compressible the plaintext is", and this is a static one-shot compression
    // with no attacker-influenced adaptive compression, so it is not a CRIME-class surface.
    if (compress) {
        // Set the flag only when compression actually shrinks: the packer returns the input
        // unchanged when no bytes were saved, and the read side decides whether to decompress
        // based on the flag
        const size_t preCompressSize = payload.size();
        payload = compressPayload(payload);
        if (payload.size() < preCompressSize) {
            header.flags |= PACK_FLAG_COMPRESSED;
        }
    }

    if (encrypt) {
        // Password → PBKDF2 → AES-256 key; salt/IV are randomly generated and written into the
        // header (packing the same password twice yields different ciphertext).
        // derivePackKey throws outright on an empty password: an encrypted artifact without a
        // password can never be decrypted again, so better to not produce it at all.
        const PackCryptoParams params = makePackCryptoParams();
        const std::vector<uint8_t> key = derivePackKey(password, params);

        setPackCryptoParams(header, params);
        payload = wingman::crypt::aesGcmEncrypt(key, packCryptoIv(params), payload);
        // keyHash stores sha256(derived key) — not the key itself; it only serves as a fast
        // password check before loading. The real boundary is the AES-GCM authentication tag.
        const std::vector<uint8_t> keyHash = packKeyFingerprint(key);
        std::memcpy(header.keyHash, keyHash.data(), std::min(keyHash.size(), sizeof(header.keyHash)));
        header.flags |= PACK_FLAG_ENCRYPTED;
    }

    header.compressedSize = payload.size();

    std::vector<uint8_t> resourceData(sizeof(PACK_HEADER) + payload.size());
    std::memcpy(resourceData.data(), &header, sizeof(PACK_HEADER));
    std::memcpy(resourceData.data() + sizeof(PACK_HEADER), payload.data(), payload.size());
    return resourceData;
}

bool Packer::copyStub() {
    std::error_code ec;

    // If the output file already exists, remove it first
    if (std::filesystem::exists(impl_->options.outputPath)) {
        std::filesystem::remove(impl_->options.outputPath, ec);
        if (ec) {
            spdlog::error("Failed to remove existing output file: {}", ec.message());
            return false;
        }
    }

    // Copy the stub executable
    std::filesystem::copy_file(impl_->options.stubPath, impl_->options.outputPath, ec);
    if (ec) {
        spdlog::error("Failed to copy stub: {} -> {}", impl_->options.stubPath, impl_->options.outputPath);
        return false;
    }

    spdlog::info("Stub copied: {} bytes", std::filesystem::file_size(impl_->options.outputPath));
    return true;
}

bool Packer::embedResource(const std::vector<uint8_t>& data) {
    // The full resource bytes (header + payload) are produced by the same platform-independent
    // code: PE embedding just puts this byte stream into a different container, so the byte
    // semantics tested on Linux are exactly the ones Windows uses.
    const std::vector<uint8_t> resourceData =
        Packer::buildResourceBytes(data, impl_->options.encrypt, impl_->options.compress, impl_->options.password);
    return platform::updatePeResource(impl_->options.outputPath, resourceData);
}

bool Packer::replaceIcon() {
    return platform::replacePeIcon(impl_->options.outputPath, impl_->options.iconPath);
}

bool Packer::setVersionInfo() {
    return platform::setPeVersionInfo(impl_->options.outputPath, impl_->options.appName, impl_->options.appVersion);
}

} // namespace wingman::runtime
