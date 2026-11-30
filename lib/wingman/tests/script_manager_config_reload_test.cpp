// Batch 10 gap-filling: branch gaps in ScriptManager config loading and
// hot-reload checks -- rejection of non-object JSON roots (loadJsonConfig),
// early exit when autoReload is off (checkReload_Locked), and stat failure
// after a script file is deleted (getFileModifiedTime).
#include <gtest/gtest.h>
#include "wingman/script_manager.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace wingman;

namespace {

class ScriptManagerConfigReloadTest : public ::testing::Test {
protected:
    void SetUp() override {
        tempDir = std::filesystem::temp_directory_path().string() + "/wingman_sm_cfg_" +
            std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())) + "_" +
            std::to_string(++instanceCounter);
        std::filesystem::create_directories(tempDir);
    }

    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(tempDir, ec);
    }

    std::string writeFile(const std::string& name, const std::string& content) {
        std::string path = tempDir + "/" + name;
        std::ofstream(path) << content;
        return path;
    }

    std::string tempDir;
    static std::atomic<int> instanceCounter;
};

std::atomic<int> ScriptManagerConfigReloadTest::instanceCounter{0};

} // namespace

TEST_F(ScriptManagerConfigReloadTest, LoadJsonConfigRejectsNonObjectRoot) {
    // loadJsonConfig's !j.is_object() branch: top-level arrays/strings/numbers are all rejected
    ScriptManager mgr;
    const auto arrPath = writeFile("arr.json", "[1, 2, 3]");
    const auto strPath = writeFile("str.json", "\"just-a-string\"");
    const auto numPath = writeFile("num.json", "42");
    const auto badPath = writeFile("bad.json", "{not valid json");

    EXPECT_FALSE(mgr.loadConfig(arrPath));
    EXPECT_FALSE(mgr.loadConfig(strPath));
    EXPECT_FALSE(mgr.loadConfig(numPath));
    EXPECT_FALSE(mgr.loadConfig(badPath));

    // Control group: a valid object root loads normally
    const auto okPath = writeFile("ok.json", R"({"k":"v"})");
    EXPECT_TRUE(mgr.loadConfig(okPath));
    EXPECT_EQ(mgr.getConfig("k", ""), "v");
}

TEST_F(ScriptManagerConfigReloadTest, CheckReloadSkipsWhenAutoReloadDisabled) {
    // checkReload_Locked's !autoReload && !globalAutoReload early-exit branch:
    // with both off by default, advancing the file mtime does not trigger reload
    ScriptManager mgr;
    const std::string path = writeFile("noreload.lua", "print('v1')");
    ASSERT_TRUE(mgr.loadScript("noreload", path));

    // Rewrite the file to advance mtime (Linux st_mtim has nanosecond precision; 20ms is enough)
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    { std::ofstream(path) << "print('v2')"; }

    // Both switches off -> early exit, mtime change ignored
    EXPECT_FALSE(mgr.checkReload("noreload"));

    // Reverse proof: with the global switch on, the same change triggers reload
    // immediately (returns true, only refreshes lastModified/state, no engine built)
    mgr.setGlobalAutoReload(true);
    EXPECT_TRUE(mgr.checkReload("noreload"));
    // Check again: lastModified already refreshed, no new change -> false
    EXPECT_FALSE(mgr.checkReload("noreload"));
}

TEST_F(ScriptManagerConfigReloadTest, CheckReloadAfterFileRemovedStatFails) {
    // getFileModifiedTime's stat-failure branch: after the script file is deleted,
    // checkReload returns 0, not greater than lastModified -> no spurious reload
    ScriptManager mgr;
    const std::string path = writeFile("vanish.lua", "print('gone')");
    ASSERT_TRUE(mgr.loadScript("vanish", path));
    mgr.setAutoReload("vanish", true);

    std::error_code ec;
    std::filesystem::remove(path, ec);
    ASSERT_FALSE(std::filesystem::exists(path));

    EXPECT_FALSE(mgr.checkReload("vanish"));
    EXPECT_TRUE(mgr.hasScript("vanish"));  // only stat failed; registry is unaffected
}

TEST_F(ScriptManagerConfigReloadTest, LoadIniConfigMissingFileFails) {
    // loadIniConfig's !file.is_open() branch: missing .ini/.cfg files are rejected
    // (loadConfig dispatches by extension; loadIniConfig itself is private)
    ScriptManager mgr;
    EXPECT_FALSE(mgr.loadConfig(tempDir + "/no_such.ini"));
    EXPECT_FALSE(mgr.loadConfig(tempDir + "/no_such.cfg"));
    EXPECT_FALSE(mgr.loadConfig(tempDir + "/no_such.txt"));
}
