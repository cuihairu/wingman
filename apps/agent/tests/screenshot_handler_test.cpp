// screenshot.capture RPC end-to-end: registerScreenshotHandlers -> real dispatcher.dispatch request ->
// assert the JPEG data URI envelope. Vision builds (WINGMAN_ENABLE_VISION) take the real path: Screen::capture ->
// BGRA->BGR -> imencode(".jpg", quality 82) -> base64; asserts the first two decoded bytes are the JPEG SOI
// marker (FF D8) plus width/height/region echo. Without X, GTEST_SKIP (graceful capture failure, as in
// platform_x11_test). Non-vision builds assert a degraded error envelope (screenshot.capture is no longer a
// registered-but-always-failing dummy path; its behavior is guarded by regression tests).
#include <gtest/gtest.h>

#include "wingman/runtime/rpc/screenshot_handler.hpp"
#include "wingman/crypt.hpp"
#include "wingman/screen.hpp"

#include <nlohmann/json.hpp>

using nlohmann::json;

namespace {

// Dispatch one screenshot.capture request (with region) and return the data object
json dispatchCapture(const std::string& rawParams) {
    wingman::rpc::RpcDispatcher dispatcher;
    wingman::rpc::registerScreenshotHandlers(dispatcher);
    const auto request = json{{"method", "screenshot.capture"},
                              {"id", "vision-e2e"},
                              {"params", json::parse(rawParams)}};
    const auto response = json::parse(dispatcher.dispatch(request.dump()));
    EXPECT_EQ(response.value("type", ""), "response");
    return response.at("data");
}

} // namespace

#ifdef WINGMAN_ENABLE_VISION

TEST(ScreenshotHandlerTest, CaptureReturnsJpegDataUri) {
    if (wingman::Screen::getScreenWidth() <= 0) {
        GTEST_SKIP() << "X display unavailable (try: Xvfb :99 & DISPLAY=:99 ctest)";
    }

    const auto data = dispatchCapture(
        R"({"region":{"x":10,"y":10,"width":64,"height":48}})");

    ASSERT_TRUE(data.value("success", false)) << data.dump();
    const auto& result = data.at("result");
    const auto image = result.at("image").get<std::string>();
    EXPECT_TRUE(image.starts_with("data:image/jpeg;base64,"));

    // The first two decoded bytes must be the JPEG SOI marker (hard evidence of the real encoding path)
    const auto bytes = wingman::crypt::base64Decode(
        image.substr(image.find(',') + 1));
    ASSERT_GT(bytes.size(), 100u);
    EXPECT_EQ(bytes[0], 0xFF);
    EXPECT_EQ(bytes[1], 0xD8);

    EXPECT_EQ(result.at("width").get<int>(), 64);
    EXPECT_EQ(result.at("height").get<int>(), 48);
    EXPECT_EQ(result.at("region").at("x").get<int>(), 10);
    EXPECT_EQ(result.at("region").at("width").get<int>(), 64);
}

TEST(ScreenshotHandlerTest, CaptureFullMonitorWhenRegionOmitted) {
    if (wingman::Screen::getScreenWidth() <= 0) {
        GTEST_SKIP() << "X display unavailable (try: Xvfb :99 & DISPLAY=:99 ctest)";
    }

    // No region -> the entire primary monitor
    const auto data = dispatchCapture("{}");
    ASSERT_TRUE(data.value("success", false)) << data.dump();
    EXPECT_GT(data.at("result").at("width").get<int>(), 0);
    EXPECT_GT(data.at("result").at("height").get<int>(), 0);
}

#else // !WINGMAN_ENABLE_VISION

TEST(ScreenshotHandlerTest, CaptureWithoutVisionReturnsErrorEnvelope) {
    // Non-vision builds (Linux default, no vcpkg vision feature enabled): the registered
    // screenshot.capture must degrade with an explicit error envelope rather than throwing or silently failing
    const auto data = dispatchCapture(
        R"({"region":{"x":0,"y":0,"width":8,"height":8}})");
    EXPECT_FALSE(data.value("success", true));
    EXPECT_NE(data.at("error").get<std::string>().find(
                  "WINGMAN_ENABLE_VISION"), std::string::npos);
}

#endif // WINGMAN_ENABLE_VISION
