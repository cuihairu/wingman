// asset.sync device-side persistence (A3 follow-up increment): lib/wingman's
// RpcDispatcher + registerAssetHandlers are cherry-picked into wingman::androidagent
// and compiled from the same source for NDK (see libs/androidagent/CMakeLists.txt list).
// This file references both symbols on the desktop and drives one full persistence
// run to guard against cherry-pick list regressions: if the list is trimmed, this
// test fails at compile/link time instead of only in the nightly NDK build.
// The authoritative behavior matrix (name allowlist / limits / atomic writes) lives
// in AssetRpcTest of lib/wingman/tests/rpc_test.cpp and is not duplicated here.
#include <gtest/gtest.h>

#include "wingman/crypt.hpp"
#include "wingman/rpc/asset_handler.hpp"

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace {

using json = nlohmann::json;
using wingman::crypt::base64Encode;
using wingman::crypt::sha256;
using wingman::rpc::registerAssetHandlers;
using wingman::rpc::RpcDispatcher;

class AndroidAssetChannelTest : public ::testing::Test {
protected:
    void SetUp() override {
        assetsDir =
            (std::filesystem::path(::testing::TempDir()) / "androidagent-assets").string();
        std::filesystem::remove_all(assetsDir);
        registerAssetHandlers(dispatcher, assetsDir);
    }

    // Request construction in the same shape as the AndroidAgent channel: method=asset.sync + params
    // (apps/android/cpp/agent forwards here via dispatchViaRpcDispatcher)
    json sync(const json& params) {
        json req = {{"method", "asset.sync"}, {"id", "1"}, {"params", params}};
        return json::parse(dispatcher.dispatch(req.dump()));
    }

    static std::string b64(const std::string& raw) {
        return base64Encode({raw.begin(), raw.end()});
    }

    RpcDispatcher dispatcher;
    std::string assetsDir;
};

TEST_F(AndroidAssetChannelTest, SyncWritesFileAndReturnsPath) {
    const std::string content = "fake-template-bytes";
    json response = sync({
        {"name", "btn_ok.png"},
        {"contentBase64", b64(content)},
        {"sha256", sha256(content)},
    });
    ASSERT_TRUE(response["data"]["success"].get<bool>());
    const std::string path = response["data"]["result"]["path"].get<std::string>();
    EXPECT_EQ(std::filesystem::path(path).filename(), "btn_ok.png");
    std::ifstream in(path, std::ios::binary);
    EXPECT_EQ((std::string{std::istreambuf_iterator<char>(in),
                           std::istreambuf_iterator<char>()}),
              content);
}

TEST_F(AndroidAssetChannelTest, SyncRejectsInvalidName) {
    json response = sync({
        {"name", "../escape.png"},
        {"contentBase64", b64("x")},
    });
    EXPECT_FALSE(response["data"]["success"].get<bool>());
    EXPECT_EQ(response["data"]["error"].get<std::string>(), "invalid asset name");
    // The rejected path must not write anything to disk
    EXPECT_FALSE(std::filesystem::exists(assetsDir));
}

TEST_F(AndroidAssetChannelTest, SyncShaMismatchRejects) {
    json response = sync({
        {"name", "btn.png"},
        {"contentBase64", b64("content")},
        {"sha256", std::string(64, '0')},
    });
    EXPECT_FALSE(response["data"]["success"].get<bool>());
    EXPECT_EQ(response["data"]["error"].get<std::string>(), "sha256 mismatch");
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::path(assetsDir) / "btn.png"));
}

} // namespace
