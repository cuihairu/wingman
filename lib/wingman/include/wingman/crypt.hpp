#pragma once

#include <string>
#include <vector>
#include <cstdint>

namespace wingman::crypt {

/// ========== AES-256-GCM Encryption ==========
///
/// Proper encryption using AES-256-GCM (authenticated encryption)
/// - Uses AES-256 with Galois/Counter Mode for authentication
/// - PBKDF2 with SHA-256 for key derivation (100,000 iterations)
/// - Random 96-bit IV for each encryption
/// - Returns base64-encoded ciphertext with IV and auth tag
///

/// Encrypt plaintext using AES-256-GCM
///
/// @param plaintext The data to encrypt
/// @param password The password (will be derived using PBKDF2)
/// @param salt Optional salt (hex string). If empty, generates random salt.
/// @return Base64-encoded string (salt + IV + ciphertext + auth tag), empty on error
std::string encryptAES(const std::string& plaintext, const std::string& password, const std::string& salt = "");

/// Decrypt AES-256-GCM encrypted data
///
/// @param ciphertext Base64-encoded string (salt + IV + ciphertext + auth tag)
/// @param password The password used for encryption
/// @return Decrypted plaintext, empty on error
std::string decryptAES(const std::string& ciphertext, const std::string& password);

/// ========== AES-256-GCM (raw bytes, caller-supplied key) ==========
///
/// Division of labor vs. encryptAES/decryptAES: those two are
/// "password-in, base64-string-out" self-describing formats (salt + IV
/// embedded in the payload, fixed PBKDF2 iteration count). This pair only
/// consumes/produces raw bytes, with the key and IV supplied by the caller
/// — for formats that need custom key derivation and a binary header
/// layout (e.g. runtime-packed resources PACK_HEADER, see
/// apps/agent/include/wingman/runtime/resource_pack.hpp).
///

/// Encrypt with AES-256-GCM using a caller-provided key
///
/// @param key 32-byte key (AES-256)
/// @param iv Initialization vector, 1..16 bytes (12 recommended by GCM)
/// @param plaintext Data to encrypt (may be empty)
/// @return ciphertext || 16-byte auth tag
/// @throws std::invalid_argument on wrong key/iv length
/// @throws std::runtime_error when an OpenSSL call fails
///
/// Length limit: plaintext is passed to OpenSSL EVP_*Update as int, so a
/// single call must be < 2 GiB. Callers of this function are the script
/// payloads in PE resources (DWORD size field, magnitudes in the KB range);
/// no runtime guard is imposed — if the limit is exceeded, the packer fails
/// first while reading the script file.
std::vector<uint8_t> aesGcmEncrypt(const std::vector<uint8_t>& key,
                                   const std::vector<uint8_t>& iv,
                                   const std::vector<uint8_t>& plaintext);

/// Decrypt AES-256-GCM data and verify the auth tag
///
/// @param key 32-byte key used for encryption
/// @param iv Initialization vector used for encryption
/// @param ciphertextWithTag ciphertext || 16-byte auth tag
/// @return plaintext (may be empty)
/// @throws std::invalid_argument on wrong key/iv/input length
/// @throws std::runtime_error when authentication fails (wrong key or tampered
///         data) or an OpenSSL call fails
std::vector<uint8_t> aesGcmDecrypt(const std::vector<uint8_t>& key,
                                   const std::vector<uint8_t>& iv,
                                   const std::vector<uint8_t>& ciphertextWithTag);

/// ========== Key Derivation ==========

/// Derive a key from password using PBKDF2
///
/// @param password The password
/// @param salt The salt (hex string)
/// @param iterations Number of PBKDF2 iterations (default: 100000)
/// @param keyLen Desired key length in bytes (default: 32 for AES-256)
/// @return Derived key as hex string
std::string deriveKey(const std::string& password, const std::string& salt, int iterations = 100000, size_t keyLen = 32);

/// Generate random salt for key derivation
///
/// @param length Salt length in bytes (default: 16)
/// @return Salt as hex string
std::string generateSalt(size_t length = 16);

/// ========== Utility Functions ==========

/// Encode data to base64
std::string base64Encode(const std::vector<uint8_t>& data);

/// Decode base64 to data
std::vector<uint8_t> base64Decode(const std::string& encoded);

/// Convert bytes to hex string
std::string bytesToHex(const std::vector<uint8_t>& bytes);

/// Convert hex string to bytes
std::vector<uint8_t> hexToBytes(const std::string& hex);

/// Generate random bytes
std::vector<uint8_t> randomBytes(size_t length);

/// Hash data using SHA-256
std::string sha256(const std::string& data);

/// Hash data using SHA-512
std::string sha512(const std::string& data);

} // namespace wingman::crypt
