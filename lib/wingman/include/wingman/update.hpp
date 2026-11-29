#pragma once

#include <cstdint>
#include <string>

namespace wingman {

// Auto-update client core (ROADMAP M8.1). The server implementation is in
// orchestrator/server/internal/handlers/update.go: admin publishes artifacts +
// manifest; the client polls latest and fetches via download, verifies sha256
// before committing the file name (verify first, then enable).

// Manifest fields in the server's latest response. url is a relative path
// (/api/v1/update/download/<id>); the caller joins it with the server base URL.
struct UpdateManifest {
    std::string version;
    std::string url;
    std::string sha256; // lowercase hex
    int64_t size = 0;
    std::string notes;
    bool mandatory = false;
    // File name uploaded by the server at publish time (e.g.
    // wingman-1.0.1-setup.exe). Defaults to empty; the client then falls back
    // to the last segment of url or wingman-<version> for the on-disk name.
    std::string fileName;

    // Parse from the latest response JSON; returns false if the manifest
    // object is missing or any of version/url/sha256 is missing or empty
    static bool parse(const std::string& body, UpdateManifest& out);
};

// Semantic version comparison, same semantics as the server-side Go
// compareUpdateVersions: first compare numeric x.y.z components; if the triple
// is equal, release > pre-release (1.2.3 > 1.2.3-beta.1, pre-release suffix in
// lexicographic order); build metadata (+...) is ignored (semver §10); a triple
// that fails to parse counts as 0.0.0.
// Returns <0 / 0 / >0.
int compareUpdateVersions(const std::string& a, const std::string& b);

// Stream-compute a file's sha256 and compare it against expectedHex (lowercase
// hex); returns false if the file does not exist, fails to read, or the hash
// does not match.
bool verifyFileSha256(const std::string& path, const std::string& expectedHex);

// Query the latest manifest: GET <baseUrl>/api/v1/update/latest; channel/
// platform/arch are appended to the query only when non-empty (empty = use the
// server defaults stable/windows/amd64; values must be URL-safe tokens, the
// server's publish side already produces them under the same convention).
// Returns false on non-2xx HTTP or parse failure. Builds without CURL always
// return false.
bool checkUpdateLatest(const std::string& baseUrl,
                       const std::string& channel,
                       const std::string& platform,
                       const std::string& arch,
                       UpdateManifest& out);

// Download the artifact to destPath: write a <destPath>.part temp file first;
// when sha256Hex is non-empty, rename to the final name only after
// verification passes (a partial or tampered artifact never clobbers an
// existing file).
// Builds without CURL always return false.
bool downloadUpdateArtifact(const std::string& url,
                            const std::string& destPath,
                            const std::string& sha256Hex);

} // namespace wingman
