// The thin bitmap image codec layer: platform branches for fromFile/save
// (GDI+/ImageIO/OpenCV/BMP fallback) and the cross-platform template matching
// core are consolidated in the platform partition (screen_image_codec.cpp).
// This header exposes only the template matching entry point shared by all
// Screen platform implementations (no platform macros).
#pragma once

#include "wingman/screen.hpp"

#include <string>

namespace wingman {

// Template matching core (shared by Windows and Linux vision builds): imread
// template → convert screenshot BGRA data to BGR → TM_CCOEFF_NORMED → minMaxLoc
// threshold check, single scale. regionOrigin is the on-screen origin of the
// screenshot region (used to translate result coordinates back into screen
// coordinates). Defined only in Windows / WINGMAN_ENABLE_VISION builds;
// macOS's findImage is an always-false stub and does not reference this symbol.
bool matchTemplateOnBitmap(const std::string& imagePath, uint8_t* bgraData,
                           int width, int height, const Point& regionOrigin,
                           double threshold, Point& result);

} // namespace wingman
