#pragma once

// HMAC-SHA256 / SHA-256 (A3-P2 challenge-response, docs/agent-token-auth-design.md
// §6.1). Self-contained rather than pulling in OpenSSL: agentcore needs a single HMAC
// call, so this keeps the dependency set at zero (no openssl package to add for Android
// NDK builds), and unit tests can verify it against RFC 4231 standard vectors.
//
// Byte semantics match the Go server's tokenMAC (internal/agent/listener.go) exactly:
//   mac = HMAC-SHA256(ASCII bytes of keyHex, ASCII bytes of messageHex)
// The challenge response uses it directly with key = ASCII bytes of
// sha256Hex(token) and message = ASCII bytes of nonce.

#include <cstdint>
#include <string>

namespace wingman::runtime {

// SHA-256 digest (raw bytes in, 32 raw bytes out).
auto sha256(const std::string& message) -> std::string;

// SHA-256 digest (lowercase hex out).
auto sha256Hex(const std::string& message) -> std::string;

// HMAC-SHA256 (raw bytes in, 32 raw bytes out; standard RFC 2104 ipad/opad).
auto hmacSha256(const std::string& key, const std::string& message) -> std::string;

// HMAC-SHA256 (lowercase hex out): key/message take part as the ASCII bytes of the hex
// strings themselves — matching the server-side tokenMAC byte semantics. The challenge
// response uses it directly as:
//   hmacSha256HexKey(sha256Hex(token), nonceHex)
auto hmacSha256HexKey(const std::string& keyHex, const std::string& messageHex) -> std::string;

} // namespace wingman::runtime
