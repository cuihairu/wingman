// Vision benchmark (requires a WINGMAN_ENABLE_VISION build + usable display):
// screenshot and find-color/find-image are the hot paths of pixel triggers and
// the script vision surface. Under an Xvfb solid-color desktop, find-color
// hit vs miss costs differ; here it is measured in tiers of "full-screen miss"
// (worst-case scan) and "known-position hit".
// The template image is synthesized at runtime into a temp directory (unique
// filename, cleaned up on exit).

#include "bench.hpp"

#include <wingman/screen.hpp>
#include <wingman/vision.hpp>

#include <opencv2/opencv.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

using namespace wingman;
using wingman::bench::Bench;

namespace {

// 32x32 noise template (solid templates have a biased match cost in a miss
// scan; noise is closer to a real UI crop); written to a temp PNG for findImage to read from disk.
std::string writeTempTemplate() {
    cv::Mat tpl(32, 32, CV_8UC4);
    cv::randu(tpl, cv::Scalar(0, 0, 0, 255), cv::Scalar(255, 255, 255, 255));
    const auto path = (std::filesystem::temp_directory_path() /
        ("wingman_bench_tpl_" + std::to_string(::getpid()) + ".png")).string();
    cv::imwrite(path, tpl);
    return path;
}

} // namespace

int main() {
    const int w = Screen::getScreenWidth();
    const int h = Screen::getScreenHeight();
    if (w <= 0 || h <= 0) {
        std::cout << "no usable display (set DISPLAY), skipping vision bench\n";
        return 0;
    }
    std::cout << "display: " << w << "x" << h << "\n";

    Bench b("vision");

    b.header("screenshot");
    b.run("Screen::capture full screen", [&] {
        auto frame = Screen::capture();
        (void)frame;
    }, 30);

    b.header("find color (full screen)");
    const Color missColor{0x12, 0x34, 0x56, 0xFF};
    const Rect full(0, 0, w, h);
    b.run("findColor full-screen miss (tol=10)", [&] {
        auto hit = Vision::findColor(missColor, 10, full);
        (void)hit;
    }, 50);

    // Use the desktop's own pixels as the hit baseline: sample the actual
    // top-left color, which is guaranteed to hit
    const auto frame = Screen::capture();
    Color hitColor{0, 0, 0, 255};
    if (frame) {
        const auto pixel = frame->getPixel(0, 0);
        hitColor = Color{pixel.r, pixel.g, pixel.b, 255};
    }
    b.run("findColor full-screen hit (tol=0)", [&] {
        auto hit = Vision::findColor(hitColor, 0, full);
        (void)hit;
    }, 50);

    b.header("find image (full screen)");
    const std::string tpl = writeTempTemplate();
    b.run("findImage 32x32 template full-screen miss", [&] {
        auto match = Vision::findImage(tpl, 0.8);
        (void)match;
    }, 20);
    std::error_code ec;
    std::filesystem::remove(tpl, ec);

    std::cout << "\ndone\n";
    return 0;
}
