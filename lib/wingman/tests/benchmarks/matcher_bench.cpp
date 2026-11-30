// PatternMatcher::templateMatch matching-core benchmark: the script findImage
// implementation on the Android and trigger paths (the desktop Vision::findImage
// uses OpenCV, does not go through here).
// Pure synthetic Bitmap, no display required — frame/template sizes aligned with
// vision_bench's findImage scenario (1600x1000 full screen vs a 32x32 noise
// template) for side-by-side readings across the two.
// Compare in pairs on the same machine under the same load (see
// docs/benchmarks.md for optimization records).

#include "bench.hpp"

#include "wingman/screen.hpp"
#include "wingman/vision/image_analyzer.hpp"

#include <cstdint>

using namespace wingman;
using wingman::bench::Bench;

namespace {

// LCG noise frame: deterministic per-pixel fill (non-solid like a real UI
// crop, avoiding the matching-cost distortion of a solid template in a miss scan)
Bitmap noiseBitmap(int w, int h, uint32_t seed) {
    Bitmap bmp(w, h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            seed = seed * 1103515245u + 12345u;
            const auto r = static_cast<uint8_t>((seed >> 16) & 0xFF);
            seed = seed * 1103515245u + 12345u;
            const auto g = static_cast<uint8_t>((seed >> 16) & 0xFF);
            seed = seed * 1103515245u + 12345u;
            const auto b = static_cast<uint8_t>((seed >> 16) & 0xFF);
            bmp.setPixel(x, y, Color(r, g, b));
        }
    }
    return bmp;
}

} // namespace

int main() {
    const int fw = 1600;
    const int fh = 1000;
    Bitmap frame = noiseBitmap(fw, fh, 424242);
    Bitmap tpl = noiseBitmap(32, 32, 999);

    Bench b("matcher");

    b.header("templateMatch full-screen search (1600x1000 vs 32x32, worst-case miss)");
    Point best;
    b.run("templateMatch full-screen miss", [&] {
        best = Point{};
        (void)wingman::vision::PatternMatcher::templateMatch(frame, tpl, best, Rect{});
    }, 1);

    b.header("templateMatch region-limited (400x300, proportionally scaled real-world usage)");
    Bitmap small = noiseBitmap(400, 300, 77);
    b.run("templateMatch 400x300 region miss", [&] {
        best = Point{};
        (void)wingman::vision::PatternMatcher::templateMatch(small, tpl, best, Rect{});
    }, 30);

    std::cout << "\ndone\n";
    return 0;
}
