// Bitmap pure core implementation (A2, extracted from screen.cpp).
//
// Contains only Bitmap memory semantics with zero platform-macro
// dependencies (construction/copy/move/assignment/pixel read-write), so
// both the Android NDK build and the local lua_tests can link Bitmap
// lightly without dragging in screen.cpp's platform branches (Win GDI+ /
// mac CoreGraphics / Linux X11 — note that __ANDROID__ also defines
// __linux__, so X11 wiring does not apply under the NDK).
//
// fromFile/save and the platform Screen implementations remain in
// screen.cpp (that file is within the platform-boundary allowlist, and
// platform-macro changes add no new allowlist entry).

#include "wingman/screen.hpp"

#include <cstring>

namespace wingman {

// ============================================================================
// Bitmap Implementation
// ============================================================================

Bitmap::Bitmap(int width, int height)
    : m_width(width), m_height(height),
      m_data(new uint8_t[width * height * 4]()) {
    // Value-initialize array to zeros (prevents garbage data)
}

Bitmap::Bitmap(const Bitmap& other)
    : m_width(other.m_width), m_height(other.m_height),
      m_data(new uint8_t[m_width * m_height * 4]) {
    std::memcpy(m_data.get(), other.m_data.get(), m_width * m_height * 4);
}

Bitmap::Bitmap(Bitmap&& other) noexcept
    : m_width(other.m_width), m_height(other.m_height),
      m_data(std::move(other.m_data)) {
    other.m_width = 0;
    other.m_height = 0;
}

Bitmap::~Bitmap() = default;

Bitmap& Bitmap::operator=(const Bitmap& other) {
    if (this != &other) {
        m_width = other.m_width;
        m_height = other.m_height;
        m_data.reset(new uint8_t[m_width * m_height * 4]);
        std::memcpy(m_data.get(), other.m_data.get(), m_width * m_height * 4);
    }
    return *this;
}

Bitmap& Bitmap::operator=(Bitmap&& other) noexcept {
    if (this != &other) {
        m_width = other.m_width;
        m_height = other.m_height;
        m_data = std::move(other.m_data);
        other.m_width = 0;
        other.m_height = 0;
    }
    return *this;
}

Color Bitmap::getPixel(int x, int y) const {
    if (x < 0 || x >= m_width || y < 0 || y >= m_height) {
        return Color();
    }
    const uint8_t* p = m_data.get() + (y * m_width + x) * 4;
    return Color(p[2], p[1], p[0], p[3]);
}

void Bitmap::setPixel(int x, int y, const Color& color) {
    if (x < 0 || x >= m_width || y < 0 || y >= m_height) {
        return;
    }
    uint8_t* p = m_data.get() + (y * m_width + x) * 4;
    p[0] = color.b;
    p[1] = color.g;
    p[2] = color.r;
    p[3] = color.a;
}

} // namespace wingman
