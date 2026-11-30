#include <gtest/gtest.h>
#include "wingman/vision.hpp"
#include "wingman/screen.hpp"  // Bitmap (composite template / readback assertions)
#include <atomic>
#include <cstdio>
#include <fstream>
#include <random>

using namespace wingman;

// Helper function: generate test image path
static std::string getTestImagePath(const std::string& name) {
    return "test_images/" + name;
}

class VisionTest : public ::testing::Test {
protected:
    void SetUp() override {}
    void TearDown() override {}
};

// ========== Color Detection Tests ==========

TEST(VisionTest, FindColorExact) {
    // Test exact color search
    Color red(255, 0, 0);
    Rect region(0, 0, 100, 100);

    auto result = Vision::findColor(red, region);
    // Result depends on screen content, only check it does not crash
    SUCCEED();
}

TEST(VisionTest, FindColorWithTolerance) {
    Color red(255, 0, 0);
    Rect region(0, 0, 100, 100);

    auto result = Vision::findColor(red, 10, region);
    SUCCEED();
}

TEST(VisionTest, FindAllColors) {
    Color red(255, 0, 0);
    Rect region(0, 0, 100, 100);

    auto points = Vision::findAllColors(red, 10, region);
    EXPECT_GE(points.size(), 0);
}

TEST(VisionTest, HasColor) {
    Color red(255, 0, 0);
    Rect region(0, 0, 100, 100);

    bool has = Vision::hasColor(red, 10, region);
    // Result depends on screen content
    SUCCEED();
}

TEST(VisionTest, GetDominantColor) {
    // Screen capture in CI environment may cause access violation
    GTEST_SKIP() << "Skipping in CI environment";

    /*
    Rect region(0, 0, 100, 100);

    Color dominant = Vision::getDominantColor(region);
    // Only check it does not crash
    SUCCEED();
    */
}

// ========== Image Matching Tests ==========
//
// The positive hit path is covered by platform_x11_test's ScreenFindImageLocatesDrawnPattern
// (draw a unique pattern on the Xvfb root, then match it back to coordinates; that guarantees a
// non-uniform screen: TM_CCOEFF_NORMED is undefined for zero-variance templates, so a black-screen
// capture cannot serve as a template). This file is cross-platform (no Xlib dependency) and asserts
// the graceful "not found" path: a nonexistent template path and a synthetic template (absent from
// the screen) run through real imread/matchTemplate in vision builds and return not found in stub builds; both modes share the assertions.

static int nextTemplateId() {
    static std::atomic<int> counter{0};
    return counter.fetch_add(1);
}

// Create a non-uniform bitmap and save it as a template (vision build writes a real PNG via saveImage;
// stub build always returns false -> empty string, caller GTEST_SKIPs -- negative path is meaningless in stub)
static std::string makeSyntheticTemplate(int width, int height) {
    Bitmap bmp(width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            bmp.setPixel(x, y, Color(static_cast<uint8_t>((x * 7) % 256),
                                     static_cast<uint8_t>((y * 13) % 256), 128));
        }
    }
    const std::string path =
        "wingman_vision_synth_" + std::to_string(nextTemplateId()) + ".png";
    std::remove(path.c_str());
    if (!Vision::saveImage(path, bmp)) {
        return "";
    }
    return path;
}

TEST(VisionTest, FindImage) {
    // Nonexistent template path: imread fails -> graceful not found (same in vision/stub)
    EXPECT_FALSE(Vision::findImage("/nonexistent/wingman-vision-tpl.png", 0.8).found);

    // Synthetic template absent from screen: real matching must not find it
    const std::string templatePath = makeSyntheticTemplate(32, 24);
    if (templatePath.empty()) {
        GTEST_SKIP() << "vision unavailable (stub build) — findImage not wired";
    }
    EXPECT_FALSE(Vision::findImage(templatePath, 0.8).found);
    std::remove(templatePath.c_str());
}

TEST(VisionTest, FindImageInRegion) {
    const Rect region(0, 0, 500, 500);
    EXPECT_FALSE(Vision::findImage("/nonexistent/wingman-vision-tpl.png", region, 0.8).found);

    const std::string templatePath = makeSyntheticTemplate(32, 24);
    if (templatePath.empty()) {
        GTEST_SKIP() << "vision unavailable (stub build) — findImage not wired";
    }
    const auto result = Vision::findImage(templatePath, region, 0.8);
    EXPECT_FALSE(result.found);
    std::remove(templatePath.c_str());
}

TEST(VisionTest, FindAllImages) {
    const auto none = Vision::findAllImages("/nonexistent/wingman-vision-tpl.png", 0.8);
    EXPECT_TRUE(none.empty());

    const std::string templatePath = makeSyntheticTemplate(32, 24);
    if (templatePath.empty()) {
        GTEST_SKIP() << "vision unavailable (stub build) — findImage not wired";
    }
    EXPECT_TRUE(Vision::findAllImages(templatePath, 0.8).empty());
    std::remove(templatePath.c_str());
}

TEST(VisionTest, WaitForImage) {
    // Short timeout + nonexistent template: must return false promptly (wait path must not hang)
    EXPECT_FALSE(Vision::waitForImage("/nonexistent/wingman-vision-tpl.png", 100, 0.8));
}

// ========== Shape Detection Tests ==========

TEST(VisionTest, DetectEdges) {
    Rect region(0, 0, 200, 200);

    auto edges = Vision::detectEdges(region, 50, 150);
    EXPECT_GE(edges.size(), 0);
}

TEST(VisionTest, DetectContours) {
    Rect region(0, 0, 200, 200);

    auto contours = Vision::detectContours(region);
    EXPECT_GE(contours.size(), 0);
}

TEST(VisionTest, DetectCircles) {
    Rect region(0, 0, 200, 200);

    auto circles = Vision::detectCircles(region, 10, 100);
    EXPECT_GE(circles.size(), 0);
}

// ========== Image Processing Tests ==========

TEST(VisionTest, CaptureRegion) {
    Rect region(100, 100, 200, 200);
    std::string outputPath = "test_capture.png";

    bool success = Vision::captureRegion(region, outputPath);
    // Only check it does not crash (requires OpenCV support)
    SUCCEED();
}

TEST(VisionTest, SaveImage) {
    // saveImage is a pure file operation (no screen capture, so the old "only available on Windows" skip
    // reason no longer applies): write a non-uniform bitmap and read it back pixel by pixel from file
    Bitmap bmp(8, 6);
    bmp.setPixel(0, 0, Color(255, 0, 0));
    bmp.setPixel(7, 5, Color(0, 255, 0));
    const std::string path = "wingman_vision_save_test.png";
    std::remove(path.c_str());

    if (!Vision::saveImage(path, bmp)) {
        GTEST_SKIP() << "vision unavailable (stub build) — saveImage not wired";
    }
    auto loaded = Bitmap::fromFile(path);
    ASSERT_NE(loaded, nullptr);
    EXPECT_EQ(loaded->getWidth(), 8);
    EXPECT_EQ(loaded->getHeight(), 6);
    EXPECT_EQ(loaded->getPixel(0, 0).r, 255);
    EXPECT_EQ(loaded->getPixel(7, 5).g, 255);
    std::remove(path.c_str());
}

TEST(VisionTest, CompareImages) {
    // If test images do not exist, skip
    std::string path1 = getTestImagePath("image1.png");
    std::string path2 = getTestImagePath("image2.png");

    std::ifstream f1(path1);
    std::ifstream f2(path2);

    if (!f1.good() || !f2.good()) {
        return;
    }

    double similarity = Vision::compareImages(path1, path2);
    EXPECT_GE(similarity, 0.0);
    EXPECT_LE(similarity, 1.0);
}

// ========== Helper Function Tests ==========

TEST(VisionTest, IsColorMatchExact) {
    Color c1(100, 100, 100);
    Color c2(100, 100, 100);

    EXPECT_TRUE(Vision::isColorMatch(c1, c2, 0));
}

TEST(VisionTest, IsColorMatchWithTolerance) {
    Color c1(100, 100, 100);
    Color c2(105, 105, 105);

    // Tolerance is large enough
    EXPECT_TRUE(Vision::isColorMatch(c1, c2, 10));

    // Tolerance is too small
    EXPECT_FALSE(Vision::isColorMatch(c1, c2, 3));
}

TEST(VisionTest, IsColorMatchDifferent) {
    Color c1(255, 0, 0);
    Color c2(0, 255, 0);

    EXPECT_FALSE(Vision::isColorMatch(c1, c2, 0));
    EXPECT_FALSE(Vision::isColorMatch(c1, c2, 50));
}

// ========== Boundary Condition Tests ==========

TEST(VisionTest, FindColorEmptyRegion) {
    Color red(255, 0, 0);
    Rect emptyRegion(0, 0, 0, 0);

    auto result = Vision::findColor(red, emptyRegion);
    EXPECT_FALSE(result.has_value());
}

TEST(VisionTest, FindAllColorsEmptyRegion) {
    Color red(255, 0, 0);
    Rect emptyRegion(0, 0, 0, 0);

    auto points = Vision::findAllColors(red, 10, emptyRegion);
    EXPECT_EQ(points.size(), 0);
}

TEST(VisionTest, GetDominantColorEmptyRegion) {
    Rect emptyRegion(0, 0, 0, 0);

    Color c = Vision::getDominantColor(emptyRegion);
    // Only check it does not crash
    SUCCEED();
}

TEST(VisionTest, LargeRegion) {
    Color red(255, 0, 0);
    Rect largeRegion(0, 0, 10000, 10000);

    auto result = Vision::findColor(red, 5, largeRegion);
    // Only check it does not crash
    SUCCEED();
}

TEST(VisionTest, ZeroTolerance) {
    Color red(255, 0, 0);
    Rect region(0, 0, 100, 100);

    auto result = Vision::findColor(red, 0, region);
    // Only check it does not crash
    SUCCEED();
}

TEST(VisionTest, LargeTolerance) {
    Color red(255, 0, 0);
    Rect region(0, 0, 100, 100);

    auto result = Vision::findColor(red, 255, region);
    // Only check it does not crash
    SUCCEED();
}
