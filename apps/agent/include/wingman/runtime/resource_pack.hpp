#pragma once

// ========== Packed resource format (PACK_HEADER) and passphrase derivation ==========
//
// This header is the single authoritative definition of the format shared by the packer
// (write side) and the resource_loader (read side). Previously each side kept its own copy of
// the struct definition and its own `_WIN32` CryptAPI encrypt/decrypt implementation; the
// non-Windows branch was left with "XOR fake hash + reject encryption outright". Consolidating
// into one definition plus one portable implementation (wingman::crypt, OpenSSL EVP) is what
// lets Linux/macOS run the same pack → load pipeline, and Windows no longer carries two sets
// of cryptography code.
//
// Version semantics (the read side decides by these rules):
//   v1 (legacy): the encryption key was generated on the fly by the packer and only
//              sha256(key) was written into keyHash; the key itself was discarded as soon as
//              it was produced — encrypted packs were unrecoverable by construction. And since
//              `Packer::build()` at the time refused encrypt outright, **no valid v1 encrypted
//              pack ever existed**. v1 unencrypted (incl. compressed) packs remain readable.
//   v2 (current): passphrase-derived key (PBKDF2-HMAC-SHA256), with salt / IV / iteration
//              count written into reserved[]; the payload is the AES-256-GCM authenticated
//              encryption result (ciphertext || tag). Transform order is compress → encrypt
//              (the read side mirrors it as decrypt → decompress): encrypting first would leave
//              no compressible runs in the ciphertext, so "encrypt + compress" silently
//              degrades into "encrypt only". Unencrypted packs are also written as v2: the v1
//              read side neither interprets reserved[] nor checks the version number, so
//              newly written unencrypted packs still load on the old read side (backward compatible).
//
// Integrity layering (why three layers, each with its own job):
//   * AES-256-GCM tag: proves the ciphertext was not tampered with and that the correct
//     passphrase was held (wrong passphrase → tag verification fails).
//   * keyHash = sha256(derivedKey): a fingerprint of the passphrase taken **before** decryption,
//     existing only to split "wrong passphrase" and "data corruption" into two readable error
//     messages; it does not carry an independent security boundary.
//   * dataHash = sha256(original plaintext): verified after decryption. Rewriting the header
//     (changing flags / originalSize / swapping the salt in reserved, etc.) does not fail GCM
//     (the header is outside the authenticated range), but without the key an attacker cannot
//     craft a ciphertext that decrypts to arbitrary content: with the plaintext unchanged and
//     the header changed, dataHash necessarily mismatches → rejected. Header tampering is
//     thereby covered.

#include "wingman/crypt.hpp"

#include <algorithm>  // std::any_of (explicit include, no reliance on transitive includes)
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace wingman::runtime {

// ========== Format constants ==========

inline constexpr uint32_t PACK_FORMAT_VERSION_LEGACY = 1;  ///< legacy version (random key; encrypted packs unrecoverable)
inline constexpr uint32_t PACK_FORMAT_VERSION = 2;          ///< version currently written by the write side

inline constexpr uint32_t PACK_FLAG_ENCRYPTED = 0x01;   ///< data is encrypted
inline constexpr uint32_t PACK_FLAG_COMPRESSED = 0x02;  ///< data is compressed

/// Packed header (160 bytes; both sides interpret it via byte-wise memcpy — non-POD members are forbidden)
struct PACK_HEADER {
    uint8_t magic[4];         // "WMSP" (WingMan Script Pack)
    uint32_t version;         // version number
    uint32_t flags;           // flag bits
    uint64_t originalSize;    // original size
    uint64_t compressedSize;  // compressed size
    uint8_t keyHash[32];      // key hash (SHA-256 of derived key; for passphrase check, not the key itself)
    uint8_t dataHash[32];     // data hash (SHA-256 of original data)
    uint8_t reserved[64];     // reserved: used for crypto params from v2 on (see layout below)
};

static_assert(sizeof(PACK_HEADER) == 160,
              "PACK_HEADER is the on-disk layout shared by packer and loader; any size change is a breaking format change");

// ========== v2 crypto params layout inside reserved[64] ==========
//
// [0,16)   salt (PBKDF2 salt, random)
// [16,28)  IV (AES-GCM 96-bit IV, random)
// [28,32)  PBKDF2 iteration count (u32 little-endian)
// [32,64)  reserved; the write side must zero it (future new fields append from zero, and old
//          read sides ignoring them keeps newer packs loadable)

inline constexpr size_t PACK_CRYPTO_SALT_LEN = 16;
inline constexpr size_t PACK_CRYPTO_IV_LEN = 12;  // GCM-recommended 96-bit
inline constexpr size_t PACK_CRYPTO_ITERATIONS_LEN = 4;
inline constexpr size_t PACK_CRYPTO_SALT_OFFSET = 0;
inline constexpr size_t PACK_CRYPTO_IV_OFFSET = PACK_CRYPTO_SALT_OFFSET + PACK_CRYPTO_SALT_LEN;
inline constexpr size_t PACK_CRYPTO_ITERATIONS_OFFSET = PACK_CRYPTO_IV_OFFSET + PACK_CRYPTO_IV_LEN;
inline constexpr size_t PACK_CRYPTO_USED_BYTES = PACK_CRYPTO_ITERATIONS_OFFSET + PACK_CRYPTO_ITERATIONS_LEN;

static_assert(PACK_CRYPTO_USED_BYTES <= sizeof(PACK_HEADER::reserved),
              "crypto params no longer fit in reserved[]; the fix is a format version bump, not cramming in more fields");

// ========== Container conventions (only used by the Windows PE; non-Windows uses in-memory byte streams) ==========
//
// Where packed resources live in the PE: type RT_RCDATA, name 100. The write side
// (Packer::Impl::updateResource) and the read side (ResourceLoader::Impl's FindResourceA) must
// use the same value — a literal written once per side is exactly the kind of fork this header
// exists to eliminate.

inline constexpr int PACK_PE_RESOURCE_ID = 100;

inline constexpr size_t PACK_KEY_LEN = 32;                              // AES-256
inline constexpr uint32_t PACK_DEFAULT_KDF_ITERATIONS = 100000;         ///< matches the wingman::crypt default
inline constexpr uint32_t PACK_MAX_KDF_ITERATIONS = 5000000;            ///< read-side cap: rejects pathological iteration counts

/// Key derivation parameters carried in the header
struct PackCryptoParams {
    uint8_t salt[PACK_CRYPTO_SALT_LEN] = {};
    uint8_t iv[PACK_CRYPTO_IV_LEN] = {};
    uint32_t iterations = PACK_DEFAULT_KDF_ITERATIONS;
};

inline constexpr const char* PACK_MAGIC = "WMSP";

inline void setPackMagic(PACK_HEADER& header) {
    std::memcpy(header.magic, PACK_MAGIC, 4);
}

inline bool hasPackMagic(const PACK_HEADER& header) {
    return std::memcmp(header.magic, PACK_MAGIC, 4) == 0;
}

inline void writeLe32(uint8_t* out, uint32_t value) {
    out[0] = static_cast<uint8_t>(value & 0xFF);
    out[1] = static_cast<uint8_t>((value >> 8) & 0xFF);
    out[2] = static_cast<uint8_t>((value >> 16) & 0xFF);
    out[3] = static_cast<uint8_t>((value >> 24) & 0xFF);
}

inline uint32_t readLe32(const uint8_t* in) {
    return static_cast<uint32_t>(in[0]) | (static_cast<uint32_t>(in[1]) << 8) |
           (static_cast<uint32_t>(in[2]) << 16) | (static_cast<uint32_t>(in[3]) << 24);
}

/// Write the crypto params into the header's reserved section (unused trailing bytes zeroed)
inline void setPackCryptoParams(PACK_HEADER& header, const PackCryptoParams& params) {
    std::memset(header.reserved, 0, sizeof(header.reserved));
    std::memcpy(header.reserved + PACK_CRYPTO_SALT_OFFSET, params.salt, PACK_CRYPTO_SALT_LEN);
    std::memcpy(header.reserved + PACK_CRYPTO_IV_OFFSET, params.iv, PACK_CRYPTO_IV_LEN);
    writeLe32(header.reserved + PACK_CRYPTO_ITERATIONS_OFFSET, params.iterations);
}

/// Read the crypto params out of the header's reserved section; false when the iteration count
/// is 0 or above the read-side cap (0 makes PBKDF2 fail outright, and a huge value amounts to
/// making the loader burn CPU on the packer's behalf — neither is accepted)
inline bool readPackCryptoParams(const PACK_HEADER& header, PackCryptoParams& params) {
    const uint32_t iterations = readLe32(header.reserved + PACK_CRYPTO_ITERATIONS_OFFSET);
    if (iterations == 0 || iterations > PACK_MAX_KDF_ITERATIONS) {
        return false;
    }
    std::memcpy(params.salt, header.reserved + PACK_CRYPTO_SALT_OFFSET, PACK_CRYPTO_SALT_LEN);
    std::memcpy(params.iv, header.reserved + PACK_CRYPTO_IV_OFFSET, PACK_CRYPTO_IV_LEN);
    params.iterations = iterations;
    return true;
}

/// Convert the header IV into the vector aesGcm* needs (one shared conversion on both sides, instead of each hand-copying offsets)
inline std::vector<uint8_t> packCryptoIv(const PackCryptoParams& params) {
    return std::vector<uint8_t>(params.iv, params.iv + PACK_CRYPTO_IV_LEN);
}

/// Generate a fresh salt + IV per pack (packing twice with the same passphrase must yield different ciphertexts)
inline PackCryptoParams makePackCryptoParams() {
    PackCryptoParams params;
    params.iterations = PACK_DEFAULT_KDF_ITERATIONS;

    const auto salt = wingman::crypt::randomBytes(PACK_CRYPTO_SALT_LEN);
    const auto iv = wingman::crypt::randomBytes(PACK_CRYPTO_IV_LEN);
    if (salt.size() != PACK_CRYPTO_SALT_LEN || iv.size() != PACK_CRYPTO_IV_LEN) {
        throw std::runtime_error("Failed to generate pack salt/IV (RAND_bytes unavailable)");
    }
    std::memcpy(params.salt, salt.data(), PACK_CRYPTO_SALT_LEN);
    std::memcpy(params.iv, iv.data(), PACK_CRYPTO_IV_LEN);
    return params;
}

/// SHA-256 of raw bytes (32 bytes). One shared source on both sides; the Linux side no longer has a fake hash.
inline std::vector<uint8_t> sha256Bytes(const std::vector<uint8_t>& data) {
    const std::string hex = wingman::crypt::sha256(
        std::string(reinterpret_cast<const char*>(data.data()), data.size()));
    auto bytes = wingman::crypt::hexToBytes(hex);
    if (bytes.size() != 32) {
        throw std::runtime_error("SHA-256 failed");
    }
    return bytes;
}

/// Passphrase + header params → 32-byte AES-256 key (PBKDF2-HMAC-SHA256)
///
/// Empty passphrases are rejected outright: the read side's `loadScript()` password defaults
/// to ""; if not stopped here, "forgot to pass the passphrase" would degrade into a legitimate
/// decryption attempt keyed from an empty passphrase.
inline std::vector<uint8_t> derivePackKey(const std::string& password, const PackCryptoParams& params) {
    if (password.empty()) {
        throw std::runtime_error("Encryption requires a non-empty password");
    }
    if (params.iterations == 0 || params.iterations > PACK_MAX_KDF_ITERATIONS) {
        throw std::runtime_error("Invalid PBKDF2 iteration count in pack header");
    }

    // wingman::crypt::deriveKey interprets its salt parameter as hex (matching crypto.encryptAES's
    // public format), while the header stores raw bytes, so round-trip through hex encoding here;
    // the iteration count comes from the header rather than the default.
    const std::vector<uint8_t> salt(params.salt, params.salt + PACK_CRYPTO_SALT_LEN);
    const std::string keyHex = wingman::crypt::deriveKey(password, wingman::crypt::bytesToHex(salt),
                                                         static_cast<int>(params.iterations), PACK_KEY_LEN);
    auto key = wingman::crypt::hexToBytes(keyHex);
    if (key.size() != PACK_KEY_LEN) {
        throw std::runtime_error("Key derivation failed");
    }
    return key;
}

/// Key fingerprint (written into keyHash, used to check the passphrase before loading)
inline std::vector<uint8_t> packKeyFingerprint(const std::vector<uint8_t>& key) {
    return sha256Bytes(key);
}

inline bool packKeyFingerprintMatches(const PACK_HEADER& header, const std::vector<uint8_t>& key) {
    const std::vector<uint8_t> expected(header.keyHash, header.keyHash + 32);
    const bool hasFingerprint =
        std::any_of(expected.begin(), expected.end(), [](uint8_t b) { return b != 0; });
    if (!hasFingerprint) {
        return true;  // packs without a fingerprint (legacy/unencrypted) are not judged here; leave it to the GCM tag
    }
    return packKeyFingerprint(key) == expected;
}

/// Whether the header's dataHash is non-zero (verification is only needed when non-zero)
inline bool packHasDataHash(const PACK_HEADER& header) {
    for (size_t i = 0; i < sizeof(header.dataHash); ++i) {
        if (header.dataHash[i] != 0) {
            return true;
        }
    }
    return false;
}

} // namespace wingman::runtime
