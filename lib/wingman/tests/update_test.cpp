// Auto-update client core tests (ROADMAP M8.1): version comparison aligned with the Go server,
// manifest parsing, file sha256 verification; file:// end-to-end (fetch manifest + download artifact)
// compiled only with WINGMAN_HAS_CURL (same condition as the wingman library, see tests CMake).
#include <gtest/gtest.h>

#include "wingman/crypt.hpp"
#include "wingman/update.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

namespace fs = std::filesystem;

namespace {

// Field shape aligned with the server HandleLatest response body
std::string makeLatestBody(const std::string& version, const std::string& sha) {
    return std::string(R"({"success":true,"manifest":{"version":")" + version +
                       R"(","url":"/api/v1/update/download/1","sha256":")" + sha +
                       R"(","size":7,"notes":"n","mandatory":true,"fileName":"wingman-)" +
                       version + R"(-setup.exe","publishedAt":"2026-01-01T00:00:00Z"}})");
}

void writeFile(const fs::path& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary);
    ASSERT_TRUE(out.is_open());
    out << content;
}

// file:// triple-slash form (Windows drive path file:///C:/... and POSIX file:///... both work)
std::string fileUrlOf(const fs::path& path) {
    const std::string s = path.string();
    return (s.front() == '/') ? "file://" + s : "file:///" + s;
}

struct TempDir {
    fs::path path;

    TempDir() : path(fs::temp_directory_path() /
                     ("wingman-update-test-" + std::to_string(std::random_device{}()))) {
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

} // namespace

// ========== compareUpdateVersions ==========

TEST(UpdateVersionCompare, NumericOrdering) {
    EXPECT_GT(wingman::compareUpdateVersions("1.10.0", "1.9.0"), 0);
    EXPECT_LT(wingman::compareUpdateVersions("1.9.0", "1.10.0"), 0);
    EXPECT_EQ(wingman::compareUpdateVersions("1.10.0", "1.10.0"), 0);
    EXPECT_GT(wingman::compareUpdateVersions("2.0.0", "1.99.99"), 0);
    EXPECT_GT(wingman::compareUpdateVersions("0.2.0", "0.1.9"), 0);
}

TEST(UpdateVersionCompare, PrereleaseRules) {
    // Same triplet: release > prerelease; prerelease suffixes compared lexicographically
    EXPECT_GT(wingman::compareUpdateVersions("2.0.0", "2.0.0-beta.1"), 0);
    EXPECT_LT(wingman::compareUpdateVersions("2.0.0-beta.1", "2.0.0"), 0);
    EXPECT_GT(wingman::compareUpdateVersions("2.0.0-beta.2", "2.0.0-beta.1"), 0);
    EXPECT_EQ(wingman::compareUpdateVersions("2.0.0-beta.1", "2.0.0-beta.1"), 0);
    // A higher-triplet prerelease still outranks a lower-triplet release (semver semantics, matching server Go)
    EXPECT_GT(wingman::compareUpdateVersions("2.0.0-beta.1", "1.10.0"), 0);
}

TEST(UpdateVersionCompare, MetadataIgnored) {
    // Build metadata is ignored in comparison (semver section 10)
    EXPECT_EQ(wingman::compareUpdateVersions("1.2.3+build.5", "1.2.3"), 0);
    EXPECT_EQ(wingman::compareUpdateVersions("1.2.3+a", "1.2.3+b"), 0);
}

TEST(UpdateVersionCompare, UnparsableCountsAsZero) {
    // Invalid triplet parsing falls back to 0.0.0 (release surface guarded by server version regex; lenient here)
    EXPECT_GT(wingman::compareUpdateVersions("1.2.3", "not-a-version"), 0);
    EXPECT_GT(wingman::compareUpdateVersions("1.2.3", "1.2"), 0);
    EXPECT_EQ(wingman::compareUpdateVersions("abc", "bad"), 0);
}

// ========== UpdateManifest::parse ==========

TEST(UpdateManifestParse, FullBody) {
    wingman::UpdateManifest m;
    ASSERT_TRUE(wingman::UpdateManifest::parse(makeLatestBody("1.2.3", "abc123"), m));
    EXPECT_EQ(m.version, "1.2.3");
    EXPECT_EQ(m.url, "/api/v1/update/download/1");
    EXPECT_EQ(m.sha256, "abc123");
    EXPECT_EQ(m.size, 7);
    EXPECT_EQ(m.notes, "n");
    EXPECT_TRUE(m.mandatory);
    EXPECT_EQ(m.fileName, "wingman-1.2.3-setup.exe");
}

TEST(UpdateManifestParse, DefaultsWhenOptionalFieldsMissing) {
    wingman::UpdateManifest m;
    ASSERT_TRUE(wingman::UpdateManifest::parse(
        R"({"success":true,"manifest":{"version":"1.0.0","url":"u","sha256":"s"}})", m));
    EXPECT_EQ(m.size, 0);
    EXPECT_FALSE(m.mandatory);
    EXPECT_TRUE(m.notes.empty());
    EXPECT_TRUE(m.fileName.empty());
}

TEST(UpdateManifestParse, RejectsMalformed) {
    wingman::UpdateManifest m;
    EXPECT_FALSE(wingman::UpdateManifest::parse("", m));
    EXPECT_FALSE(wingman::UpdateManifest::parse("not json", m));
    EXPECT_FALSE(wingman::UpdateManifest::parse(R"({"success":true})", m));                       // Missing manifest
    EXPECT_FALSE(wingman::UpdateManifest::parse(R"({"manifest":{"version":"1.0.0"}})", m));       // Missing url/sha256
    EXPECT_FALSE(wingman::UpdateManifest::parse(R"({"manifest":{"version":"","url":"u","sha256":"s"}})", m));
    EXPECT_FALSE(wingman::UpdateManifest::parse(R"({"manifest":{"version":1,"url":"u","sha256":"s"}})", m));
}

// ========== verifyFileSha256 ==========

TEST(UpdateVerifySha256, MatchesAndRejects) {
    TempDir dir;
    const fs::path file = dir.path / "artifact.bin";
    const std::string content = "wingman setup payload";
    writeFile(file, content);

    EXPECT_TRUE(wingman::verifyFileSha256(file.string(), wingman::crypt::sha256(content)));
    EXPECT_FALSE(wingman::verifyFileSha256(file.string(), std::string(64, '0')));
    EXPECT_FALSE(wingman::verifyFileSha256((dir.path / "missing.bin").string(),
                                           wingman::crypt::sha256(content)));
}

TEST(UpdateVerifySha256, StreamsBeyondSingleChunk) {
    TempDir dir;
    // 3MiB > 1MiB chunk buffer, covering multiple DigestUpdate rounds
    const std::string big(3 << 20, 'x');
    const fs::path file = dir.path / "big.bin";
    writeFile(file, big);
    EXPECT_TRUE(wingman::verifyFileSha256(file.string(), wingman::crypt::sha256(big)));
}

// ========== file:// end-to-end (requires CURL) ==========

#if defined(WINGMAN_HAS_CURL)

TEST(UpdateTransport, FetchLatestViaFileScheme) {
    TempDir dir;
    // checkUpdateLatest always appends /api/v1/update/latest (without query),
    // so use a same-named, extensionless file to serve the response body
    const fs::path manifestFile = dir.path / "api" / "v1" / "update" / "latest";
    fs::create_directories(manifestFile.parent_path());

    const std::string content = "update artifact payload";
    const std::string sum = wingman::crypt::sha256(content);
    writeFile(manifestFile, makeLatestBody("1.2.3", sum));

    // Empty channel/platform/arch = no query appended, server defaults apply
    wingman::UpdateManifest m;
    EXPECT_TRUE(wingman::checkUpdateLatest(fileUrlOf(dir.path), "", "", "", m));
    EXPECT_EQ(m.version, "1.2.3");
    EXPECT_EQ(m.sha256, sum);
    EXPECT_EQ(m.url, "/api/v1/update/download/1");

    // Missing source -> false
    wingman::UpdateManifest miss;
    EXPECT_FALSE(wingman::checkUpdateLatest(fileUrlOf(dir.path / "no-such-root"), "", "", "", miss));
}

TEST(UpdateTransport, DownloadArtifactVerifiesSha) {
    TempDir dir;
    const fs::path src = dir.path / "setup-1.2.3.exe";
    const std::string content = "update artifact payload";
    writeFile(src, content);
    const std::string sum = wingman::crypt::sha256(content);

    const fs::path dest = dir.path / "out" / "setup.exe";
    ASSERT_TRUE(wingman::downloadUpdateArtifact(fileUrlOf(src), dest.string(), sum));
    std::ifstream in(dest, std::ios::binary);
    const std::string got((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(got, content);
    // The temporary .part file was renamed into place; none remains
    EXPECT_FALSE(fs::exists(dest.string() + ".part"));

    // sha256 mismatch -> rejected with no partial artifact left behind
    const fs::path dest2 = dir.path / "out2" / "setup.exe";
    EXPECT_FALSE(wingman::downloadUpdateArtifact(fileUrlOf(src), dest2.string(), std::string(64, '0')));
    EXPECT_FALSE(fs::exists(dest2));
    EXPECT_FALSE(fs::exists(dest2.string() + ".part"));

    // Missing source -> false
    const fs::path dest3 = dir.path / "out3" / "setup.exe";
    EXPECT_FALSE(wingman::downloadUpdateArtifact(fileUrlOf(dir.path / "missing.bin"), dest3.string(), ""));
    EXPECT_FALSE(fs::exists(dest3));
}

#endif // WINGMAN_HAS_CURL
