// Behavior tests for app_paths (app data dir / platform name): directory
// creation, naming convention, platform name enumeration.
// Every CI platform provides HOME / the user profile, so the appDataDir happy
// path should be non-empty and already exist.

#include "wingman/platform/app_paths.hpp"

#include <gtest/gtest.h>

#include <filesystem>

TEST(AppPathsTest, AppDataDirCreatedAndNamed) {
    const auto dir = wingman::platform::appDataDir();

    ASSERT_FALSE(dir.empty());
    EXPECT_EQ(dir.filename().string(), "wingman");
    EXPECT_TRUE(std::filesystem::exists(dir));
    EXPECT_TRUE(std::filesystem::is_directory(dir));
}

TEST(AppPathsTest, AppDataDirIdempotent) {
    const auto first = wingman::platform::appDataDir();
    const auto second = wingman::platform::appDataDir();
    EXPECT_EQ(first, second);
}

TEST(AppPathsTest, PlatformNameIsKnownValue) {
    const auto name = wingman::platform::platformName();
    EXPECT_TRUE(name == "windows" || name == "linux" || name == "macos")
        << "unexpected platform name: " << name;
}
