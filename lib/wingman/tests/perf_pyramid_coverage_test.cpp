#include <gtest/gtest.h>
#include "wingman/performance.hpp"
#include "wingman/screen.hpp"

#include <filesystem>
#include <string>

using namespace wingman;

// PerformanceManager::fastFindImage pyramid path coverage (2026-11-08 coverage closure):
// buildPyramid/pyramidMatch previously had zero coverage — the existing performance_test only
// uses 32x32 templates, which fail the `templ.cols > 50 && templ.rows > 50` pyramid condition
// (line 159) and take the plain matchTemplate path. This file drives >50x50 templates
// (default useImagePyramids=true, minPyramidLevel=2):
//   1. No-match path: synthetic noise template (never on screen) → pyramidMatch returns false
//      at the top level when maxVal<threshold (lines 380-382) → fastFindImage false (line 166).
//   2. Hit path: crop a real screen capture to 60x60 as the template (a true subimage, so the
//      correlation coefficient is ~1 at every level), verifying per-level prediction refinement
//      and the final top-level result location (lines 358-370/384-390).
// GTEST_SKIP if screen capture fails or the crop is near-constant (CCOEFF_NORMED degenerates),
// since the environment cannot produce valid content — not a test failure.

#ifdef WINGMAN_ENABLE_VISION

namespace {

const std::string kTempDir = (std::filesystem::temp_directory_path() /
                              "wingman_pyramid_test").string();

std::string writeImage(const std::string& name, const cv::Mat& bgr) {
    std::filesystem::create_directories(kTempDir);
    const std::string path = (std::filesystem::path(kTempDir) / name).string();
    cv::imwrite(path, bgr);
    return path;
}

} // namespace

TEST(PerfPyramidCoverageTest, FastFindImagePyramidNoMatchReturnsFalse) {
    auto& mgr = PerformanceManager::instance();
    const PerformanceConfig origCfg = mgr.getConfig();

    PerformanceConfig cfg;
    cfg.enableImageCache = true;
    cfg.useImagePyramids = true;   // true by default, pinned explicitly
    cfg.minPyramidLevel = 2;
    mgr.setConfig(cfg);
    mgr.clearCache();

    // 60x60 synthetic random-noise template: >50x50 triggers the pyramid path; noise is not on screen → no match
    cv::Mat noise(60, 60, CV_8UC3);
    cv::randu(noise, cv::Scalar(0, 0, 0), cv::Scalar(255, 255, 255));
    const std::string path = writeImage("pyramid_noise.png", noise);

    Point result;
    // 100x100 region: template smaller than region (passes line 155); on successful capture it enters the pyramid branch
    EXPECT_FALSE(mgr.fastFindImage(path, Rect(0, 0, 100, 100), 0.95, result));

    mgr.clearCache();
    mgr.setConfig(origCfg);
    std::filesystem::remove_all(kTempDir);
}

TEST(PerfPyramidCoverageTest, FastFindImagePyramidHitRefinesResult) {
    auto& mgr = PerformanceManager::instance();
    const PerformanceConfig origCfg = mgr.getConfig();

    PerformanceConfig cfg;
    cfg.enableImageCache = true;
    cfg.useImagePyramids = true;
    cfg.minPyramidLevel = 2;
    mgr.setConfig(cfg);
    mgr.clearCache();

    // Capture a real screen region and crop a 60x60 subimage as the template (a true subimage → correlation ~1 at every level).
    auto bitmap = Screen::capture(Rect(0, 0, 120, 120));
    if (!bitmap) {
        mgr.setConfig(origCfg);
        GTEST_SKIP() << "Screen::capture unavailable in this environment";
    }
    if (bitmap->getWidth() < 80 || bitmap->getHeight() < 80) {
        mgr.setConfig(origCfg);
        GTEST_SKIP() << "screen too small for a 60x60 crop";
    }

    // BGRA → BGR (fastFindImage converts the screen with BGRA2BGR internally; the template from imread is already BGR)
    cv::Mat screenMat(bitmap->getHeight(), bitmap->getWidth(), CV_8UC4,
                      const_cast<uint8_t*>(bitmap->getData()));
    cv::Mat screenBGR;
    cv::cvtColor(screenMat, screenBGR, cv::COLOR_BGRA2BGR);
    const cv::Mat crop = screenBGR(cv::Rect(10, 10, 60, 60)).clone();

    // Constant region → CCOEFF_NORMED degenerates (division by zero); skip instead of asserting
    cv::Scalar mean, stddev;
    cv::meanStdDev(crop, mean, stddev);
    if (stddev[0] + stddev[1] + stddev[2] < 1.0) {
        mgr.setConfig(origCfg);
        GTEST_SKIP() << "screen crop is near-constant (CCOEFF_NORMED degenerate)";
    }

    const std::string path = writeImage("pyramid_hit.png", crop);

    // The template is a real subimage from (10,10) → should hit at (10,10) (±2 tolerance). The screen
    // may drift between captures (cursor/animation), so retry up to 3 times before asserting.
    bool found = false;
    Point result;
    for (int attempt = 0; attempt < 3 && !found; ++attempt) {
        found = mgr.fastFindImage(path, Rect(0, 0, 120, 120), 0.95, result);
    }
    ASSERT_TRUE(found) << "pyramid hit not found after 3 attempts";
    EXPECT_NEAR(result.x, 10, 2);
    EXPECT_NEAR(result.y, 10, 2);

    mgr.clearCache();
    mgr.setConfig(origCfg);
    std::filesystem::remove_all(kTempDir);
}

#endif // WINGMAN_ENABLE_VISION
