#include <gtest/gtest.h>

#include "wingman/crypt.hpp"
#include "wingman/runtime/packer.hpp"
#include "wingman/runtime/resource_loader.hpp"
#include "wingman/runtime/resource_pack.hpp"

#include <algorithm>
#include <cstddef>  // offsetof (build tampered headers by field offset)
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace wingman::runtime {
namespace {

using wingman::crypt::hexToBytes;

std::vector<uint8_t> bytesOf(const std::string& text) {
    return std::vector<uint8_t>(text.begin(), text.end());
}

std::string textOf(const std::vector<uint8_t>& bytes) {
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

bool isAllZero(const uint8_t* data, size_t len) {
    return std::all_of(data, data + len, [](uint8_t b) { return b == 0; });
}

/// Field offsets in the resource byte stream (reserved starts 64 bytes before the end of the header)
size_t reservedOffset() {
    return sizeof(PACK_HEADER) - sizeof(PACK_HEADER::reserved);
}

/// Capture the failure reason text (error callback for loadScriptFromBytes)
struct ErrorSink {
    std::string message;
    ResourceLoader::ErrorCallback callback() {
        return [this](const std::string& m) { message = m; };
    }
};

/// Manually build a PACK_HEADER + payload to construct inputs the packer never emits
/// (legacy versions, unknown versions, rewritten header fields)
std::vector<uint8_t> makeRawPack(uint32_t version,
                                 uint32_t flags,
                                 const std::vector<uint8_t>& payload,
                                 const std::vector<uint8_t>& dataHash = {},
                                 const PackCryptoParams* crypto = nullptr) {
    PACK_HEADER header = {};
    setPackMagic(header);
    header.version = version;
    header.flags = flags;
    header.originalSize = payload.size();
    header.compressedSize = payload.size();
    if (!dataHash.empty()) {
        std::memcpy(header.dataHash, dataHash.data(), std::min(dataHash.size(), sizeof(header.dataHash)));
    }
    if (crypto) {
        setPackCryptoParams(header, *crypto);
    }

    std::vector<uint8_t> bytes(sizeof(PACK_HEADER) + payload.size());
    std::memcpy(bytes.data(), &header, sizeof(PACK_HEADER));
    std::memcpy(bytes.data() + sizeof(PACK_HEADER), payload.data(), payload.size());
    return bytes;
}

PACK_HEADER readHeaderOf(const std::vector<uint8_t>& resource) {
    PACK_HEADER header = {};
    std::memcpy(&header, resource.data(), sizeof(PACK_HEADER));
    return header;
}

/// Slice the payload (skip the header)
std::vector<uint8_t> payloadOf(const std::vector<uint8_t>& resource) {
    return std::vector<uint8_t>(resource.begin() + static_cast<long>(sizeof(PACK_HEADER)), resource.end());
}

/// The compressor matches runs of the same byte >=4 times (see the constant left index data[i - j]
/// in packer.cpp's compressPayload, which does not advance with count), so only data with long repeated runs compresses.
std::string textWithByteRuns() {
    std::string text;
    text.reserve(60000);
    for (int i = 0; i < 2000; ++i) {
        text += "line " + std::to_string(i) + ": " + std::string(24, ' ') + "\n";
    }
    return text;
}

const std::string kScript = "print('hello wingman')\n";
const std::string kPassword = "correct horse battery staple";

// ========== format layout ==========

TEST(ResourcePackFormatTest, HeaderLayoutIsLocked) {
    // Size is an on-disk contract shared by writer and reader: adding fields or changing alignment must be an intentional version bump
    EXPECT_EQ(sizeof(PACK_HEADER), 160u);
    EXPECT_EQ(PACK_CRYPTO_USED_BYTES, 32u);
    EXPECT_LE(PACK_CRYPTO_USED_BYTES, sizeof(PACK_HEADER::reserved));
}

TEST(ResourcePackFormatTest, MagicIsRecognised) {
    PACK_HEADER header = {};
    EXPECT_FALSE(hasPackMagic(header));
    setPackMagic(header);
    EXPECT_TRUE(hasPackMagic(header));
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(header.magic), 4), "WMSP");
}

TEST(ResourcePackFormatTest, CryptoParamsRoundTripThroughReserved) {
    PackCryptoParams written = {};
    for (size_t i = 0; i < PACK_CRYPTO_SALT_LEN; ++i) {
        written.salt[i] = static_cast<uint8_t>(i + 1);
    }
    for (size_t i = 0; i < PACK_CRYPTO_IV_LEN; ++i) {
        written.iv[i] = static_cast<uint8_t>(0xF0 + i);
    }
    written.iterations = 123456;

    PACK_HEADER header = {};
    setPackMagic(header);
    setPackCryptoParams(header, written);

    // Iteration count is stored as little-endian 4 bytes after salt/IV
    EXPECT_EQ(readLe32(header.reserved + PACK_CRYPTO_ITERATIONS_OFFSET), 123456u);
    // Unused trailing bytes must stay zero (future fields are appended from zero so old readers can ignore them)
    EXPECT_TRUE(isAllZero(header.reserved + PACK_CRYPTO_USED_BYTES,
                          sizeof(header.reserved) - PACK_CRYPTO_USED_BYTES));

    PackCryptoParams readBack = {};
    ASSERT_TRUE(readPackCryptoParams(header, readBack));
    EXPECT_EQ(std::memcmp(readBack.salt, written.salt, PACK_CRYPTO_SALT_LEN), 0);
    EXPECT_EQ(std::memcmp(readBack.iv, written.iv, PACK_CRYPTO_IV_LEN), 0);
    EXPECT_EQ(readBack.iterations, written.iterations);
    EXPECT_EQ(packCryptoIv(readBack), std::vector<uint8_t>(written.iv, written.iv + PACK_CRYPTO_IV_LEN));
}

TEST(ResourcePackFormatTest, ReadRejectsBogusIterationCounts) {
    PACK_HEADER header = {};
    setPackMagic(header);
    PackCryptoParams params;

    // 0 makes PBKDF2 fail outright
    writeLe32(header.reserved + PACK_CRYPTO_ITERATIONS_OFFSET, 0);
    EXPECT_FALSE(readPackCryptoParams(header, params));

    // Above the upper bound would force the loader to burn CPU on the packer's behalf
    writeLe32(header.reserved + PACK_CRYPTO_ITERATIONS_OFFSET, PACK_MAX_KDF_ITERATIONS + 1);
    EXPECT_FALSE(readPackCryptoParams(header, params));

    // The boundary value itself is acceptable
    writeLe32(header.reserved + PACK_CRYPTO_ITERATIONS_OFFSET, PACK_MAX_KDF_ITERATIONS);
    ASSERT_TRUE(readPackCryptoParams(header, params));
    EXPECT_EQ(params.iterations, PACK_MAX_KDF_ITERATIONS);
}

TEST(ResourcePackFormatTest, Le32IsLittleEndian) {
    uint8_t bytes[4] = {};
    writeLe32(bytes, 0x12345678u);
    EXPECT_EQ(bytes[0], 0x78);
    EXPECT_EQ(bytes[1], 0x56);
    EXPECT_EQ(bytes[2], 0x34);
    EXPECT_EQ(bytes[3], 0x12);
    EXPECT_EQ(readLe32(bytes), 0x12345678u);
}

// ========== key derivation ==========

TEST(ResourcePackKeyTest, Sha256BytesMatchesKnownVector) {
    // Matches crypt::sha256's hex vector; here we need the raw 32 bytes
    const auto digest = sha256Bytes(bytesOf("abc"));
    ASSERT_EQ(digest.size(), 32u);
    EXPECT_EQ(digest, hexToBytes("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
}

TEST(ResourcePackKeyTest, DerivedKeyIsDeterministicForSamePasswordAndSalt) {
    const PackCryptoParams params = makePackCryptoParams();
    const auto a = derivePackKey(kPassword, params);
    const auto b = derivePackKey(kPassword, params);
    EXPECT_EQ(a, b);
    EXPECT_EQ(a.size(), PACK_KEY_LEN);
}

TEST(ResourcePackKeyTest, DerivedKeyChangesWithPasswordSaltOrIterations) {
    const PackCryptoParams params = makePackCryptoParams();
    EXPECT_NE(derivePackKey(kPassword, params), derivePackKey("another password", params));

    PackCryptoParams otherSalt = params;
    otherSalt.salt[0] ^= 0x01;
    EXPECT_NE(derivePackKey(kPassword, params), derivePackKey(kPassword, otherSalt));

    PackCryptoParams fewer = params;
    fewer.iterations = 1000;
    EXPECT_NE(derivePackKey(kPassword, params), derivePackKey(kPassword, fewer));
}

TEST(ResourcePackKeyTest, EmptyPasswordIsRejected) {
    // The reader's loadScript() password parameter defaults to "": without a guard here at derivation time,
    // "forgot to pass a password" degrades into a normal decryption attempt using an empty-password-derived key
    const PackCryptoParams params = makePackCryptoParams();
    EXPECT_THROW(derivePackKey("", params), std::runtime_error);
}

TEST(ResourcePackKeyTest, GeneratedParamsAreFreshAndSane) {
    const auto a = makePackCryptoParams();
    const auto b = makePackCryptoParams();
    EXPECT_EQ(a.iterations, PACK_DEFAULT_KDF_ITERATIONS);
    // Two packs with the same password must produce different salt/IV
    EXPECT_NE(std::memcmp(a.salt, b.salt, PACK_CRYPTO_SALT_LEN), 0);
    EXPECT_NE(std::memcmp(a.iv, b.iv, PACK_CRYPTO_IV_LEN), 0);
}

TEST(ResourcePackKeyTest, FingerprintMatchesOnlyTheRightKey) {
    const PackCryptoParams params = makePackCryptoParams();
    const auto key = derivePackKey(kPassword, params);

    PACK_HEADER header = {};
    setPackMagic(header);
    const auto fingerprint = packKeyFingerprint(key);
    std::memcpy(header.keyHash, fingerprint.data(), fingerprint.size());

    EXPECT_TRUE(packKeyFingerprintMatches(header, key));
    EXPECT_FALSE(packKeyFingerprintMatches(header, derivePackKey("wrong", params)));

    // An all-zero fingerprint (unencrypted/legacy pack) is not judged here; leave it to the GCM tag
    PACK_HEADER noFingerprint = {};
    setPackMagic(noFingerprint);
    EXPECT_TRUE(packKeyFingerprintMatches(noFingerprint, key));
}

// ========== writer side: buildResourceBytes ==========

TEST(ResourcePackBuildTest, PlainPackCarriesNoV2OnlyState) {
    const auto resource = Packer::buildResourceBytes(bytesOf(kScript), false, true, "");
    const auto header = readHeaderOf(resource);

    EXPECT_TRUE(hasPackMagic(header));
    EXPECT_EQ(header.version, PACK_FORMAT_VERSION);
    EXPECT_EQ(header.flags & PACK_FLAG_ENCRYPTED, 0u);
    // Unencrypted packs write no crypto params: reserved all zero + no key fingerprint.
    // Old readers (which do not know v2 and ignore reserved) can therefore still load newly written unencrypted packs - the basis for backward compatibility.
    EXPECT_TRUE(isAllZero(header.keyHash, sizeof(header.keyHash)))
        << "unencrypted pack must not leave a key fingerprint";
    EXPECT_TRUE(isAllZero(header.reserved, sizeof(header.reserved)));
    EXPECT_EQ(header.originalSize, kScript.size());
    EXPECT_EQ(header.compressedSize, payloadOf(resource).size());
    // dataHash is over the original plaintext (not the compressed/encrypted bytes)
    EXPECT_EQ(std::vector<uint8_t>(header.dataHash, header.dataHash + sizeof(header.dataHash)),
              sha256Bytes(bytesOf(kScript)));
}

TEST(ResourcePackBuildTest, EncryptedPackPublishesParamsButNeverTheKey) {
    const auto resource = Packer::buildResourceBytes(bytesOf(kScript), true, true, kPassword);
    const auto header = readHeaderOf(resource);

    EXPECT_EQ(header.version, PACK_FORMAT_VERSION);
    EXPECT_NE(header.flags & PACK_FLAG_ENCRYPTED, 0u);

    PackCryptoParams params;
    ASSERT_TRUE(readPackCryptoParams(header, params));
    EXPECT_EQ(params.iterations, PACK_DEFAULT_KDF_ITERATIONS);

    // keyHash is sha256(key): neither the key itself nor the password
    const auto key = derivePackKey(kPassword, params);
    const std::vector<uint8_t> storedKeyHash(header.keyHash, header.keyHash + sizeof(header.keyHash));
    EXPECT_EQ(storedKeyHash, packKeyFingerprint(key));
    EXPECT_NE(storedKeyHash, key);

    // Neither plaintext nor password may appear in the output
    const std::string asText = textOf(resource);
    EXPECT_EQ(asText.find(kScript), std::string::npos);
    EXPECT_EQ(asText.find(kPassword), std::string::npos);
}

TEST(ResourcePackBuildTest, EncryptionRequiresAPassword) {
    EXPECT_THROW(Packer::buildResourceBytes(bytesOf(kScript), true, true, ""), std::runtime_error);
}

TEST(ResourcePackBuildTest, SameInputTwiceProducesDifferentBytes) {
    const auto a = Packer::buildResourceBytes(bytesOf(kScript), true, true, kPassword);
    const auto b = Packer::buildResourceBytes(bytesOf(kScript), true, true, kPassword);
    EXPECT_NE(a, b) << "if random salt/IV broke, the same password and plaintext would yield recognizable fixed ciphertext";
}

TEST(ResourcePackBuildTest, CompressionFlagOnlySetWhenItPays) {
    // Incompressible data: setting COMPRESSED would make the reader decompress bytes that were never compressed
    const std::vector<uint8_t> incompressible = wingman::crypt::randomBytes(4096);
    const auto header = readHeaderOf(Packer::buildResourceBytes(incompressible, false, true, ""));
    EXPECT_EQ(header.flags & PACK_FLAG_COMPRESSED, 0u);
    EXPECT_EQ(header.compressedSize, incompressible.size());

    // Compressible data should actually shrink and set the flag
    const std::string repetitive(4096, 'A');
    const auto packedHeader = readHeaderOf(Packer::buildResourceBytes(bytesOf(repetitive), false, true, ""));
    EXPECT_NE(packedHeader.flags & PACK_FLAG_COMPRESSED, 0u);
    EXPECT_LT(packedHeader.compressedSize, repetitive.size());
}

// ========== round-trip: pack -> load ==========

class ResourcePackRoundTripTest : public ::testing::TestWithParam<bool> {};

TEST_P(ResourcePackRoundTripTest, PlainAndEncryptedBothRestoreExactBytes) {
    const bool encrypt = GetParam();
    ErrorSink errors;
    const auto resource =
        Packer::buildResourceBytes(bytesOf(kScript), encrypt, true, encrypt ? kPassword : "");

    const auto loaded =
        ResourceLoader::loadScriptFromBytes(resource, encrypt ? kPassword : "", errors.callback());
    ASSERT_TRUE(loaded.has_value()) << errors.message;
    EXPECT_TRUE(errors.message.empty());
    EXPECT_EQ(textOf(loaded->data), kScript);
    EXPECT_EQ(loaded->name, "embedded");
    EXPECT_FALSE(loaded->isBytecode);
}

TEST_P(ResourcePackRoundTripTest, LargeIncompressiblePayloadRoundTrips) {
    const bool encrypt = GetParam();
    const std::vector<uint8_t> payload = wingman::crypt::randomBytes(20000);
    ErrorSink errors;

    const auto resource =
        Packer::buildResourceBytes(payload, encrypt, true, encrypt ? kPassword : "");
    // Incompressible -> no COMPRESSED flag, but the load path must still work
    EXPECT_EQ(readHeaderOf(resource).flags & PACK_FLAG_COMPRESSED, 0u);

    const auto loaded =
        ResourceLoader::loadScriptFromBytes(resource, encrypt ? kPassword : "", errors.callback());
    ASSERT_TRUE(loaded.has_value()) << errors.message;
    EXPECT_EQ(loaded->data, payload);
}

TEST_P(ResourcePackRoundTripTest, LargeCompressiblePayloadRoundTrips) {
    const bool encrypt = GetParam();
    const std::string big = textWithByteRuns();
    ErrorSink errors;

    const auto resource =
        Packer::buildResourceBytes(bytesOf(big), encrypt, true, encrypt ? kPassword : "");
    const auto header = readHeaderOf(resource);
    // Both flags set at once: transforms run compress -> encrypt, so encrypted packs can shrink too
    ASSERT_NE(header.flags & PACK_FLAG_COMPRESSED, 0u);
    ASSERT_EQ(header.flags & PACK_FLAG_ENCRYPTED, encrypt ? PACK_FLAG_ENCRYPTED : 0u);
    ASSERT_LT(header.compressedSize, big.size());

    const auto loaded =
        ResourceLoader::loadScriptFromBytes(resource, encrypt ? kPassword : "", errors.callback());
    ASSERT_TRUE(loaded.has_value()) << errors.message;
    EXPECT_EQ(loaded->data, bytesOf(big));
    EXPECT_EQ(header.originalSize, big.size());
}

TEST_P(ResourcePackRoundTripTest, PayloadWithoutByteRunsStaysUncompressedAndStillRoundTrips) {
    // Pin an easily misread fact: ordinary script source (no runs of >=4 identical bytes) does not compress,
    // so the COMPRESSED flag stays clear and the payload is stored verbatim - "compression failed" is not a load failure cause.
    const bool encrypt = GetParam();
    std::string source;
    for (int i = 0; i < 2000; ++i) {
        source += "local v" + std::to_string(i) + " = compute(i) -- repeat repeat repeat\n";
    }
    ErrorSink errors;

    const auto resource =
        Packer::buildResourceBytes(bytesOf(source), encrypt, true, encrypt ? kPassword : "");
    const auto header = readHeaderOf(resource);
    EXPECT_EQ(header.flags & PACK_FLAG_COMPRESSED, 0u);
    EXPECT_EQ(header.compressedSize, payloadOf(resource).size());

    const auto loaded =
        ResourceLoader::loadScriptFromBytes(resource, encrypt ? kPassword : "", errors.callback());
    ASSERT_TRUE(loaded.has_value()) << errors.message;
    EXPECT_EQ(loaded->data, bytesOf(source));
}

TEST_P(ResourcePackRoundTripTest, EmptyPayloadRoundTrips) {
    // Empty scripts are not valid products (build() rejects them), but the format itself must express them: empty plaintext != load failure
    const bool encrypt = GetParam();
    ErrorSink errors;
    const auto resource = Packer::buildResourceBytes({}, encrypt, true, encrypt ? kPassword : "");

    const auto loaded =
        ResourceLoader::loadScriptFromBytes(resource, encrypt ? kPassword : "", errors.callback());
    ASSERT_TRUE(loaded.has_value()) << errors.message;
    EXPECT_TRUE(loaded->data.empty());
    EXPECT_FALSE(loaded->isBytecode);
}

TEST_P(ResourcePackRoundTripTest, BytecodeSignatureIsDetectedAfterDecoding) {
    const bool encrypt = GetParam();
    const std::vector<uint8_t> bytecode = {0x1B, 'L', 'u', 'a', 0x54, 0x00, 0x19, 0x93, 0x01, 0x02};
    ErrorSink errors;

    const auto resource =
        Packer::buildResourceBytes(bytecode, encrypt, true, encrypt ? kPassword : "");
    const auto loaded =
        ResourceLoader::loadScriptFromBytes(resource, encrypt ? kPassword : "", errors.callback());
    ASSERT_TRUE(loaded.has_value()) << errors.message;
    EXPECT_TRUE(loaded->isBytecode);
    EXPECT_EQ(loaded->data, bytecode);
}

INSTANTIATE_TEST_SUITE_P(Modes, ResourcePackRoundTripTest, ::testing::Bool(),
                         [](const ::testing::TestParamInfo<bool>& info) {
                             return info.param ? "Encrypted" : "Plain";
                         });

// ========== negative paths: passwords and tampering ==========

TEST(ResourcePackFailureTest, WrongPasswordIsRejected) {
    ErrorSink errors;
    const auto resource = Packer::buildResourceBytes(bytesOf(kScript), true, true, kPassword);

    const auto loaded = ResourceLoader::loadScriptFromBytes(resource, "totally-wrong", errors.callback());
    EXPECT_FALSE(loaded.has_value());
    // The password fingerprint rejects before decryption (the GCM tag would also reject; here we want the message that distinguishes "wrong password")
    EXPECT_NE(errors.message.find("Incorrect password"), std::string::npos) << errors.message;
}

TEST(ResourcePackFailureTest, MissingPasswordIsRejected) {
    ErrorSink errors;
    const auto resource = Packer::buildResourceBytes(bytesOf(kScript), true, true, kPassword);

    const auto loaded = ResourceLoader::loadScriptFromBytes(resource, "", errors.callback());
    EXPECT_FALSE(loaded.has_value());
    EXPECT_NE(errors.message.find("requires a password"), std::string::npos) << errors.message;
}

TEST(ResourcePackFailureTest, TamperedCiphertextFailsAuthentication) {
    ErrorSink errors;
    auto resource = Packer::buildResourceBytes(bytesOf(kScript), true, true, kPassword);
    resource.back() ^= 0xFF;  // the GCM tag is stored at the end alongside the payload

    const auto loaded = ResourceLoader::loadScriptFromBytes(resource, kPassword, errors.callback());
    EXPECT_FALSE(loaded.has_value());
    EXPECT_NE(errors.message.find("authentication failed"), std::string::npos) << errors.message;
}

TEST(ResourcePackFailureTest, TamperedSaltReadsAsWrongPassword) {
    ErrorSink errors;
    auto resource = Packer::buildResourceBytes(bytesOf(kScript), true, true, kPassword);
    resource[reservedOffset() + PACK_CRYPTO_SALT_OFFSET] ^= 0xFF;

    const auto loaded = ResourceLoader::loadScriptFromBytes(resource, kPassword, errors.callback());
    EXPECT_FALSE(loaded.has_value());
    // A changed salt -> a different derived key -> the fingerprint rejects first. This saves a useless AES
    // operation and, more importantly, avoids reporting a tampered header as "data corruption" and sending the user to check the disk.
    EXPECT_NE(errors.message.find("Incorrect password"), std::string::npos) << errors.message;
}

TEST(ResourcePackFailureTest, TamperedIvFailsAuthentication) {
    ErrorSink errors;
    auto resource = Packer::buildResourceBytes(bytesOf(kScript), true, true, kPassword);
    resource[reservedOffset() + PACK_CRYPTO_IV_OFFSET] ^= 0xFF;

    const auto loaded = ResourceLoader::loadScriptFromBytes(resource, kPassword, errors.callback());
    EXPECT_FALSE(loaded.has_value());
    // IV does not participate in derivation, so the key fingerprint still matches -> the GCM tag catches it (authenticated encryption authenticates the IV too)
    EXPECT_NE(errors.message.find("authentication failed"), std::string::npos) << errors.message;
}

TEST(ResourcePackFailureTest, TamperedIterationsRejected) {
    ErrorSink errors;
    auto resource = Packer::buildResourceBytes(bytesOf(kScript), true, true, kPassword);
    // Set the iteration count (reserved[28,32)) to an out-of-range value: the header is intact but derivation must refuse it
    writeLe32(resource.data() + reservedOffset() + PACK_CRYPTO_ITERATIONS_OFFSET,
              PACK_MAX_KDF_ITERATIONS + 1);

    const auto loaded = ResourceLoader::loadScriptFromBytes(resource, kPassword, errors.callback());
    EXPECT_FALSE(loaded.has_value());
    EXPECT_NE(errors.message.find("crypto parameters"), std::string::npos) << errors.message;
}

TEST(ResourcePackFailureTest, TruncatedPayloadRejected) {
    ErrorSink errors;
    auto resource = Packer::buildResourceBytes(bytesOf(kScript), true, true, kPassword);
    resource.pop_back();

    const auto loaded = ResourceLoader::loadScriptFromBytes(resource, kPassword, errors.callback());
    EXPECT_FALSE(loaded.has_value());
    EXPECT_NE(errors.message.find("Payload size mismatch"), std::string::npos) << errors.message;
}

TEST(ResourcePackFailureTest, PlainPackTamperingCaughtByDataHash) {
    // Unencrypted packs have no GCM tag to rely on; integrity rests entirely on dataHash -
    // this is a real check on Linux: the old implementation's verification always returned true in the non-Windows branch
    ErrorSink errors;
    auto resource = Packer::buildResourceBytes(bytesOf(kScript), false, false, "");
    resource[sizeof(PACK_HEADER)] ^= 0xFF;

    const auto loaded = ResourceLoader::loadScriptFromBytes(resource, "", errors.callback());
    EXPECT_FALSE(loaded.has_value());
    EXPECT_NE(errors.message.find("Hash verification failed"), std::string::npos) << errors.message;
}

TEST(ResourcePackFailureTest, HeaderClaimingCompressionIsRejected) {
    // The header is outside the GCM authentication scope and v1 unencrypted packs have no tag to rely on:
    // rewriting flags to claim compression is ultimately caught by "decoded bytes mismatch originalSize/dataHash".
    ErrorSink errors;
    auto resource = Packer::buildResourceBytes(bytesOf(kScript), false, false, "");
    resource[offsetof(PACK_HEADER, flags)] ^= PACK_FLAG_COMPRESSED;  // an unencrypted pack's flags were 0

    const auto loaded = ResourceLoader::loadScriptFromBytes(resource, "", errors.callback());
    ASSERT_FALSE(loaded.has_value());
    EXPECT_TRUE(errors.message.find("Decoded size mismatch") != std::string::npos ||
                errors.message.find("Hash verification failed") != std::string::npos)
        << errors.message;
}

TEST(ResourcePackFailureTest, HeaderHidingCompressionIsRejected) {
    // The header is outside the GCM authentication scope: clearing an encrypted pack's COMPRESSED bit makes decryption
    // "succeed", but yields compressed bytes - caught by the originalSize / dataHash checks.
    ErrorSink errors;
    const std::string big = textWithByteRuns();
    auto resource = Packer::buildResourceBytes(bytesOf(big), true, true, kPassword);
    ASSERT_NE(readHeaderOf(resource).flags & PACK_FLAG_COMPRESSED, 0u);
    resource[offsetof(PACK_HEADER, flags)] &= ~PACK_FLAG_COMPRESSED;

    const auto loaded = ResourceLoader::loadScriptFromBytes(resource, kPassword, errors.callback());
    ASSERT_FALSE(loaded.has_value());
    EXPECT_TRUE(errors.message.find("Decoded size mismatch") != std::string::npos ||
                errors.message.find("Hash verification failed") != std::string::npos)
        << errors.message;
}

TEST(ResourcePackFailureTest, ForgedKeyFingerprintStillFailsGcm) {
    // The password fingerprint is only a fast pre-decryption check, not a security boundary: rewrite keyHash to the
    // fingerprint of "the attacker's key" and the corresponding password passes the precheck - but the ciphertext still
    // cannot be decrypted (the GCM tag is authoritative).
    const std::string decoyPassword = "attacker-chosen-password";
    ErrorSink errors;
    auto resource = Packer::buildResourceBytes(bytesOf(kScript), true, true, kPassword);

    PackCryptoParams params;
    ASSERT_TRUE(readPackCryptoParams(readHeaderOf(resource), params));
    const auto decoyFingerprint = packKeyFingerprint(derivePackKey(decoyPassword, params));
    std::copy(decoyFingerprint.begin(), decoyFingerprint.end(),
              resource.begin() + offsetof(PACK_HEADER, keyHash));

    const auto loaded = ResourceLoader::loadScriptFromBytes(resource, decoyPassword, errors.callback());
    EXPECT_FALSE(loaded.has_value());
    EXPECT_EQ(errors.message.find("Incorrect password"), std::string::npos)
        << "precheck bypassed by a self-consistent fingerprint; failure should be authentication: " << errors.message;
    EXPECT_NE(errors.message.find("authentication failed"), std::string::npos) << errors.message;
}

TEST(ResourcePackFailureTest, BadMagicAndShortInputRejected) {
    ErrorSink errors;
    std::vector<uint8_t> garbage(200, 0x5A);
    EXPECT_FALSE(ResourceLoader::loadScriptFromBytes(garbage, "", errors.callback()).has_value());
    EXPECT_NE(errors.message.find("magic"), std::string::npos) << errors.message;

    errors.message.clear();
    const std::vector<uint8_t> tooSmall(16, 0);
    EXPECT_FALSE(ResourceLoader::loadScriptFromBytes(tooSmall, "", errors.callback()).has_value());
    EXPECT_NE(errors.message.find("too small"), std::string::npos) << errors.message;
}

TEST(ResourcePackFailureTest, LegacyV1EncryptedPackIsRejectedOutright) {
    // v1's random key leaves only sha256(key) and is unrecoverable by construction; build() also rejected encrypt back then,
    // so no legitimate product contains such a pack - encountering one means corruption or forgery; no "guess the key" fallback.
    ErrorSink errors;
    const auto resource = makeRawPack(PACK_FORMAT_VERSION_LEGACY, PACK_FLAG_ENCRYPTED, bytesOf(kScript),
                                      sha256Bytes(bytesOf(kScript)));

    const auto loaded = ResourceLoader::loadScriptFromBytes(resource, kPassword, errors.callback());
    EXPECT_FALSE(loaded.has_value());
    EXPECT_NE(errors.message.find("Legacy v1"), std::string::npos) << errors.message;
}

TEST(ResourcePackFailureTest, UnknownVersionRejected) {
    ErrorSink errors;
    const auto resource = makeRawPack(PACK_FORMAT_VERSION + 1, 0, bytesOf(kScript),
                                      sha256Bytes(bytesOf(kScript)));

    const auto loaded = ResourceLoader::loadScriptFromBytes(resource, "", errors.callback());
    EXPECT_FALSE(loaded.has_value());
    EXPECT_NE(errors.message.find("Unsupported pack format version"), std::string::npos) << errors.message;
}

TEST(ResourcePackFailureTest, V1PlainPackStillLoads) {
    // The other half of backward compatibility: legacy v1 unencrypted packs (no crypto params, no fingerprint) must still load
    ErrorSink errors;
    const auto resource = makeRawPack(PACK_FORMAT_VERSION_LEGACY, 0, bytesOf(kScript),
                                      sha256Bytes(bytesOf(kScript)));

    const auto loaded = ResourceLoader::loadScriptFromBytes(resource, "", errors.callback());
    ASSERT_TRUE(loaded.has_value()) << errors.message;
    EXPECT_EQ(textOf(loaded->data), kScript);
}

}  // namespace
}  // namespace wingman::runtime
