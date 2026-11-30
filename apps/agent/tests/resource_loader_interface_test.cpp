// ResourceLoader instance interface coverage (coverage round 2026-09-30).
//
// Existing resource_pack_test.cpp only tests the static byte-level entry points (loadScriptFromBytes /
// Packer round-trip); the instance surface (construction probe / error callback / resource info / loadScript) was untested.
// The test binary is not a Packer product and has no PACK_PE_RESOURCE_ID resource, so probing reports
// "no embedded script" consistently on Linux and Windows CI; the same path can be asserted on all platforms.
//
// Established Linux behavior (the #ifdef dispatch in resource_loader.cpp):
// - detectResource()/readResourceData() always return false/{} in the non-Windows branch
//   -> loadScript always takes the "No embedded script found" early exit; the PE read leg is unreachable;
// - getExecutablePath() uses /proc/self/exe on non-Windows.
#include <gtest/gtest.h>

#include "wingman/runtime/resource_loader.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace wingman::runtime {
namespace {

TEST(ResourceLoaderInterfaceTest, ConstructionDetectsNoEmbeddedScriptInTestBinary) {
    ResourceLoader loader;
    // The test binary has no embedded script resource (only Packer products do), so probing must report "not found"
    EXPECT_FALSE(loader.hasEmbeddedScript());
}

TEST(ResourceLoaderInterfaceTest, ResourceInfoDefaultsWhenNothingEmbedded) {
    ResourceLoader loader;
    const ResourceInfo info = loader.getResourceInfo();
    EXPECT_FALSE(info.exists);
    EXPECT_EQ(info.version, 0u);
    EXPECT_EQ(info.originalSize, 0u);
    EXPECT_EQ(info.compressedSize, 0u);
    EXPECT_FALSE(info.encrypted);
    EXPECT_FALSE(info.compressed);
}

TEST(ResourceLoaderInterfaceTest, GetExecutablePathResolvesToExistingFile) {
    const std::string path = ResourceLoader::getExecutablePath();
    ASSERT_FALSE(path.empty());
    // Construction caches the same resolution (/proc/self/exe / GetModuleFileNameW)
    EXPECT_TRUE(std::filesystem::exists(path)) << "path: " << path;
}

TEST(ResourceLoaderInterfaceTest, LoadScriptWithoutEmbeddedScriptReportsViaCallback) {
    ResourceLoader loader;
    std::vector<std::string> errors;
    loader.setErrorCallback([&errors](const std::string& message) {
        errors.push_back(message);
    });

    const auto script = loader.loadScript("any-password");
    EXPECT_FALSE(script.has_value());
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_EQ(errors.front(), "No embedded script found");
}

TEST(ResourceLoaderInterfaceTest, LoadScriptWithoutCallbackFailsSilently) {
    ResourceLoader loader;
    // The failure path without a callback must not crash and still returns nullopt
    const auto script = loader.loadScript();
    EXPECT_FALSE(script.has_value());
}

TEST(ResourceLoaderInterfaceTest, ErrorCallbackIsReplaceable) {
    ResourceLoader loader;
    std::string first;
    std::string second;
    loader.setErrorCallback([&first](const std::string& message) { first = message; });
    loader.setErrorCallback([&second](const std::string& message) { second = message; });

    EXPECT_FALSE(loader.loadScript("").has_value());
    EXPECT_TRUE(first.empty()) << "old callback should have been replaced and no longer receives messages";
    EXPECT_EQ(second, "No embedded script found");
}

TEST(ResourceLoaderInterfaceTest, RepeatedLoadScriptKeepsFailingConsistently) {
    ResourceLoader loader;
    int calls = 0;
    loader.setErrorCallback([&calls](const std::string&) { ++calls; });

    EXPECT_FALSE(loader.loadScript("a").has_value());
    EXPECT_FALSE(loader.loadScript("b").has_value());
    EXPECT_EQ(calls, 2);
    // Probing results must not drift after load attempts
    EXPECT_FALSE(loader.hasEmbeddedScript());
}

} // namespace
} // namespace wingman::runtime
