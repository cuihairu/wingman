#include "wingman/vision/image_analyzer.hpp"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <thread>
#include <vector>

namespace wingman::vision {

// ========== ImageAnalyzer ==========

Rect ImageAnalyzer::getSearchRegion(const Bitmap& bitmap, const Rect& region) {
    if (region.isEmpty()) {
        return Rect{0, 0, bitmap.getWidth(), bitmap.getHeight()};
    }
    return clampRegion(region, bitmap);
}

std::optional<ColorMatch> ImageAnalyzer::findColor(
    const Bitmap& bitmap,
    const Color& target,
    const Rect& region,
    int tolerance
) {
    Rect searchRegion = getSearchRegion(bitmap, region);

    for (int y = searchRegion.y; y < searchRegion.y + searchRegion.height; ++y) {
        for (int x = searchRegion.x; x < searchRegion.x + searchRegion.width; ++x) {
            Color pixel = bitmap.getPixel(x, y);
            if (colorMatches(pixel, target, tolerance)) {
                int distance = colorDistance(pixel, target);
                double confidence = 1.0 - (std::min(distance, 255 * 255) / (255.0 * 255.0));

                return ColorMatch{
                    Point{x, y},
                    pixel,
                    distance,
                    confidence
                };
            }
        }
    }

    return std::nullopt;
}

std::vector<ColorMatch> ImageAnalyzer::findColors(
    const Bitmap& bitmap,
    const Color& target,
    const Rect& region,
    int tolerance,
    int maxCount
) {
    std::vector<ColorMatch> results;
    Rect searchRegion = getSearchRegion(bitmap, region);

    for (int y = searchRegion.y; y < searchRegion.y + searchRegion.height; ++y) {
        for (int x = searchRegion.x; x < searchRegion.x + searchRegion.width; ++x) {
            if (maxCount > 0 && results.size() >= static_cast<size_t>(maxCount)) {
                return results;
            }

            Color pixel = bitmap.getPixel(x, y);
            if (colorMatches(pixel, target, tolerance)) {
                int distance = colorDistance(pixel, target);
                double confidence = 1.0 - (std::min(distance, 255 * 255) / (255.0 * 255.0));

                results.push_back(ColorMatch{
                    Point{x, y},
                    pixel,
                    distance,
                    confidence
                });
            }
        }
    }

    return results;
}

std::optional<ImageMatch> ImageAnalyzer::findImage(
    const Bitmap& bitmap,
    const std::string& templatePath,
    const Rect& region,
    double threshold
) {
    auto templateBitmap = Bitmap::fromFile(templatePath);
    if (!templateBitmap) {
        spdlog::warn("[ImageAnalyzer] Failed to load template image: {}", templatePath);
        return std::nullopt;
    }
    return findImage(bitmap, *templateBitmap, region, threshold);
}

std::optional<ImageMatch> ImageAnalyzer::findImage(
    const Bitmap& bitmap,
    const Bitmap& templateBitmap,
    const Rect& region,
    double threshold
) {
    Rect searchRegion = getSearchRegion(bitmap, region);

    if (templateBitmap.getWidth() > searchRegion.width ||
        templateBitmap.getHeight() > searchRegion.height) {
        spdlog::warn("[ImageAnalyzer] Template larger than search region");
        return std::nullopt;
    }

    Point bestPosition;
    double bestScore = PatternMatcher::templateMatch(bitmap, templateBitmap, bestPosition, searchRegion);

    if (bestScore >= threshold) {
        return ImageMatch{
            bestPosition,
            bestScore,
            Rect{bestPosition.x, bestPosition.y, templateBitmap.getWidth(), templateBitmap.getHeight()}
        };
    }

    return std::nullopt;
}

std::optional<ColorMatch> ImageAnalyzer::findColorFromSource(
    std::shared_ptr<capture::ICaptureSource> source,
    const Color& target,
    const Rect& region,
    int tolerance
) {
    if (!source || !source->isAvailable()) {
        return std::nullopt;
    }

    auto bitmap = source->capture(region);
    if (!bitmap) {
        return std::nullopt;
    }

    return findColor(*bitmap, target, {}, tolerance);
}

void ImageAnalyzer::findColorAsync(
    const Bitmap& bitmap,
    const Color& target,
    const Rect& region,
    int tolerance,
    std::function<void(std::optional<ColorMatch>)> callback
) {
    std::thread([bitmap, target, region, tolerance, callback]() {
        auto result = ImageAnalyzer().findColor(bitmap, target, region, tolerance);
        callback(result);
    }).detach();
}

int ImageAnalyzer::colorDistance(const Color& c1, const Color& c2) {
    int dr = c1.r - c2.r;
    int dg = c1.g - c2.g;
    int db = c1.b - c2.b;
    return dr * dr + dg * dg + db * db;
}

bool ImageAnalyzer::colorMatches(const Color& c1, const Color& c2, int tolerance) {
    return colorDistance(c1, c2) <= tolerance * tolerance;
}

Rect ImageAnalyzer::clampRegion(const Rect& region, const Bitmap& bitmap) {
    Rect result = region;
    result.x = std::max(0, std::min(region.x, bitmap.getWidth() - 1));
    result.y = std::max(0, std::min(region.y, bitmap.getHeight() - 1));
    result.width = std::min(region.width, bitmap.getWidth() - result.x);
    result.height = std::min(region.height, bitmap.getHeight() - result.y);
    return result;
}

// ========== PatternMatcher ==========

std::optional<Point> PatternMatcher::matchColorPattern(
    const Bitmap& bitmap,
    const std::vector<Color>& colors,
    const std::vector<Point>& offsets,
    const Rect& region,
    int tolerance
) {
    if (colors.empty() || colors.size() != offsets.size()) {
        return std::nullopt;
    }

    Rect searchRegion = ImageAnalyzer::clampRegion(region, bitmap);

    Color firstColor = colors[0];
    Point firstOffset = offsets[0];

    for (int y = searchRegion.y; y < searchRegion.y + searchRegion.height; ++y) {
        for (int x = searchRegion.x; x < searchRegion.x + searchRegion.width; ++x) {
            Point basePos{x, y};
            Color pixel = bitmap.getPixel(basePos.x, basePos.y);

            if (!ImageAnalyzer::colorMatches(pixel, firstColor, tolerance)) {
                continue;
            }

            bool allMatch = true;
            for (size_t i = 1; i < colors.size(); ++i) {
                Point checkPos{
                    basePos.x + offsets[i].x - firstOffset.x,
                    basePos.y + offsets[i].y - firstOffset.y
                };

                if (checkPos.x < 0 || checkPos.x >= bitmap.getWidth() ||
                    checkPos.y < 0 || checkPos.y >= bitmap.getHeight()) {
                    allMatch = false;
                    break;
                }

                Color checkPixel = bitmap.getPixel(checkPos.x, checkPos.y);
                if (!ImageAnalyzer::colorMatches(checkPixel, colors[i], tolerance)) {
                    allMatch = false;
                    break;
                }
            }

            if (allMatch) {
                return basePos;
            }
        }
    }

    return std::nullopt;
}

namespace {

// Read WINGMAN_MATCHER_THREADS on every call, no caching: tests can change it within a
// single case. -1 means unset (use automatic mode); 0/1 forces serial execution; N>=2
// forces N threads and bypasses the automatic mode's size threshold.
int matcherThreadsRequested() {
    const char* raw = std::getenv("WINGMAN_MATCHER_THREADS");
    if (raw == nullptr || raw[0] == '\0') {
        return -1;
    }
    return std::atoi(raw);
}

} // namespace

double PatternMatcher::templateMatch(
    const Bitmap& bitmap,
    const Bitmap& tpl,
    Point& bestPosition,
    const Rect& region
) {
    Rect searchRegion = region.isEmpty() ?
        Rect{0, 0, bitmap.getWidth(), bitmap.getHeight()} :
        ImageAnalyzer::clampRegion(region, bitmap);

    int maxX = searchRegion.x + searchRegion.width - tpl.getWidth();
    int maxY = searchRegion.y + searchRegion.height - tpl.getHeight();

    if (maxX < searchRegion.x || maxY < searchRegion.y) {
        bestPosition = Point{0, 0};
        return 0.0;
    }

    // ===== Constant-factor optimization (output is bit-identical; golden-value regression
    // pinned by TemplateMatchGoldenBits in image_analyzer_test). The original had three
    // redundancies: the template norm was recomputed at every search position (invariant);
    // template/target pixels were re-read via getPixel (bounds checks + Color construction)
    // w*h times per position; brightness was evaluated repeatedly. With a precomputed
    // brightness plane, the inner loop only performs two double loads plus multiply-adds;
    // the accumulation order matches the original term by term (ty outer / tx inner, three
    // independent accumulators), guaranteeing bit-level identity.
    const int tw = tpl.getWidth();
    const int th = tpl.getHeight();
    const int bw = bitmap.getWidth();
    const uint8_t* const tdata = tpl.getData();
    const uint8_t* const bdata = bitmap.getData();

    // Template brightness and norm (originally invariant per position; bit pattern: ty outer /
    // tx inner accumulation)
    std::vector<double> tl(static_cast<size_t>(tw) * th);
    double sumTemplate = 0.0;
    for (int ty = 0; ty < th; ++ty) {
        for (int tx = 0; tx < tw; ++tx) {
            const uint8_t* p = tdata + (static_cast<size_t>(ty) * tw + tx) * 4;
            const double v = (p[2] + p[1] + p[0]) / 3.0;
            tl[static_cast<size_t>(ty) * tw + tx] = v;
            sumTemplate += v * v;
        }
    }
    const double sqrtSumTemplate = std::sqrt(sumTemplate);

    // Search-region brightness plane: one read per pixel (sw*sh*8B of memory, about 12.8MB
    // for a full 1600x1000 screen, negligible relative to matching cost)
    const int sw = searchRegion.width;
    const int sh = searchRegion.height;
    std::vector<double> sl(static_cast<size_t>(sw) * sh);
    for (int y = 0; y < sh; ++y) {
        const uint8_t* row =
            bdata + (static_cast<size_t>(searchRegion.y + y) * bw + searchRegion.x) * 4;
        double* out = sl.data() + static_cast<size_t>(y) * sw;
        for (int x = 0; x < sw; ++x) {
            out[x] = (row[x * 4 + 2] + row[x * 4 + 1] + row[x * 4]) / 3.0;
        }
    }

    // ===== Row-wise block parallelism (output is bit-identical; regression pinned by
    // TemplateMatchParallelBitExact in image_analyzer_test). sum/sumTarget are independent
    // for each search position; the original scan order is preserved within each block and
    // blocks are reduced in block order with strict >, so both the IEEE-754 result bits and
    // the tie order ("first maximum position wins") match the serial version.
    const int scanRows = maxY - searchRegion.y + 1;
    const int scanCols = maxX - searchRegion.x + 1;

    struct Best {
        double score = -1.0;
        int x = 0;   // coordinate relative to the search region
        int y = 0;
    };

    const auto processRows = [&](int yBegin, int yEnd, Best& best) {
        for (int y = yBegin; y < yEnd; ++y) {
            for (int x = 0; x < scanCols; ++x) {
                double sum = 0.0;
                double sumTarget = 0.0;

                for (int ty = 0; ty < th; ++ty) {
                    const double* trow = &tl[static_cast<size_t>(ty) * tw];
                    const double* srow = &sl[static_cast<size_t>(y + ty) * sw + x];
                    for (int tx = 0; tx < tw; ++tx) {
                        sum += trow[tx] * srow[tx];
                        sumTarget += srow[tx] * srow[tx];
                    }
                }

                const double denominator = sqrtSumTemplate * std::sqrt(sumTarget);
                const double score = (denominator > 0) ? (sum / denominator) : 0.0;

                if (score > best.score) {
                    best.score = score;
                    best.x = x;
                    best.y = y;
                }
            }
        }
    };

    Best best;

    const int forced = matcherThreadsRequested();
    int threads = 0;   // 0 = serial
    if (forced >= 2) {
        threads = forced;
    } else if (forced == 0 || forced == 1) {
        threads = 0;
    } else {
        // forced == -1 (unset): automatic mode
        const unsigned hc = std::thread::hardware_concurrency();
        // Threshold: blocking and thread startup cost tens of microseconds, so splitting
        // a small frame is a net loss
        if (hc >= 2 && scanRows >= 64 &&
            static_cast<size_t>(scanRows) * scanCols >= 16384) {
            threads = static_cast<int>(hc);
        }
    }

    if (threads <= 1 || scanRows < 2) {
        processRows(0, scanRows, best);
    } else {
        const int bands = std::min(threads, scanRows);
        const int base = scanRows / bands;
        const int extra = scanRows % bands;

        std::vector<Best> partials(bands);
        std::vector<std::thread> workers;
        int y = 0;
        for (int band = 0; band < bands; ++band) {
            const int rows = base + (band < extra ? 1 : 0);
            const int yBegin = y;
            y += rows;
            if (band == 0) {
                // Keep the first block on the calling thread to spawn one fewer thread
                processRows(yBegin, y, partials[0]);
                continue;
            }
            workers.emplace_back([&, band, yBegin, y]() {
                processRows(yBegin, y, partials[band]);
            });
        }
        for (auto& worker : workers) {
            worker.join();
        }
        for (const Best& partial : partials) {
            if (partial.score > best.score) {
                best = partial;
            }
        }
    }

    bestPosition = Point{searchRegion.x + best.x, searchRegion.y + best.y};
    return best.score;
}

std::optional<Point> PatternMatcher::matchEdge(
    const Bitmap& bitmap,
    const Rect& region,
    bool horizontal,
    int threshold
) {
    Rect searchRegion = region.isEmpty() ?
        Rect{0, 0, bitmap.getWidth(), bitmap.getHeight()} :
        ImageAnalyzer::clampRegion(region, bitmap);

    if (horizontal) {
        for (int y = searchRegion.y; y < searchRegion.y + searchRegion.height; ++y) {
            for (int x = searchRegion.x; x < searchRegion.x + searchRegion.width - 1; ++x) {
                Color c1 = bitmap.getPixel(x, y);
                Color c2 = bitmap.getPixel(x + 1, y);

                int diff = std::abs((int)c1.r - c2.r) +
                           std::abs((int)c1.g - c2.g) +
                           std::abs((int)c1.b - c2.b);

                if (diff >= threshold * 3) {
                    return Point{x, y};
                }
            }
        }
    } else {
        for (int x = searchRegion.x; x < searchRegion.x + searchRegion.width; ++x) {
            for (int y = searchRegion.y; y < searchRegion.y + searchRegion.height - 1; ++y) {
                Color c1 = bitmap.getPixel(x, y);
                Color c2 = bitmap.getPixel(x, y + 1);

                int diff = std::abs((int)c1.r - c2.r) +
                           std::abs((int)c1.g - c2.g) +
                           std::abs((int)c1.b - c2.b);

                if (diff >= threshold * 3) {
                    return Point{x, y};
                }
            }
        }
    }

    return std::nullopt;
}

} // namespace wingman::vision
