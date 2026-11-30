// system.* RPC handlers (runtime edition) - the old lib/wingman stub is gone;
// system.getStatus/getVersion are now provided uniformly by registerRuntimeSystemHandlers.
#include "wingman/runtime/rpc/system_handler.hpp"
#include "wingman/runtime/standalone_mode.hpp"
#include "wingman/rpc/rpc_dispatcher.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace {

using json = nlohmann::json;

class SystemHandlerTest : public ::testing::Test {
protected:
    void SetUp() override {
        standalone_ = std::make_unique<wingman::runtime::StandaloneMode>(
            wingman::runtime::StandaloneModeConfig{});
        wingman::rpc::registerRuntimeSystemHandlers(dispatcher_, "test-version",
                                                    *standalone_);
    }

    json call(const std::string& method) {
        const json request = {{"method", method}, {"id", "1"}, {"params", json::object()}};
        return json::parse(dispatcher_.dispatch(request.dump()));
    }

    wingman::rpc::RpcDispatcher dispatcher_;
    std::unique_ptr<wingman::runtime::StandaloneMode> standalone_;
};

TEST_F(SystemHandlerTest, GetStatusReportsIdleRuntime) {
    const auto response = call("system.getStatus");
    ASSERT_TRUE(response["data"]["success"].get<bool>());
    const auto& result = response["data"]["result"];
    EXPECT_EQ(result["server"], "wingman");
    EXPECT_EQ(result["version"], "test-version");
    EXPECT_TRUE(result.contains("uptime"));
    EXPECT_EQ(result["runningScripts"], 0u);
    EXPECT_FALSE(result["paused"].get<bool>());
    // Fallback values when no providers are injected (disabled/unknown)
    EXPECT_EQ(result["remoteState"], "disabled");
    EXPECT_FALSE(result["remoteConnected"].get<bool>());
    EXPECT_EQ(result["mode"], 0);
}

TEST_F(SystemHandlerTest, GetVersionReturnsRegisteredVersion) {
    const auto response = call("system.getVersion");
    ASSERT_TRUE(response["data"]["success"].get<bool>());
    const auto& result = response["data"]["result"];
    EXPECT_EQ(result["server"], "wingman");
    EXPECT_EQ(result["version"], "test-version");
    EXPECT_TRUE(result.contains("buildDate"));
}

TEST_F(SystemHandlerTest, IsPausedDefaultsToFalse) {
    const auto response = call("system.isPaused");
    ASSERT_TRUE(response["data"]["success"].get<bool>());
    EXPECT_FALSE(response["data"]["result"]["paused"].get<bool>());
}

} // namespace
