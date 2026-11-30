#pragma once

#include <gtest/gtest.h>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

// The script-layer config module singleton reads WINGMAN_CONFIG_DIR on first construction (see
// config_module.cpp). Redirect it to a process-specific temp dir during static initialization so
// no test writing through the shared singleton can touch the real repo config/config.json.
// The inline variable initializes once per including TU; setenv is idempotent, so repeats are harmless.

namespace wingman::testing {
inline const std::string kTestConfigDir = [] {
	auto dir = (fs::temp_directory_path() /
	            ("wingman_test_config_" +
	             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
	               .string();
#if defined(_WIN32)
	_putenv_s("WINGMAN_CONFIG_DIR", dir.c_str());
#else
	::setenv("WINGMAN_CONFIG_DIR", dir.c_str(), 1);
#endif
	return dir;
}();
} // namespace wingman::testing

class TempDirFixture : public ::testing::Test {
protected:
    void SetUp() override {
        tempDir_ = fs::temp_directory_path() / ("wingman_test_" + std::to_string(std::hash<std::string>{}(
            std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()) +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))));
        fs::create_directories(tempDir_);
    }

    void TearDown() override {
        std::error_code ec;
        fs::remove_all(tempDir_, ec);
    }

    const fs::path& tempDir() const { return tempDir_; }

    std::string tempDirStr() const { return tempDir_.string(); }

private:
    fs::path tempDir_;
};
