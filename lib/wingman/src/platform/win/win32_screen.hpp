// Windows screenshot thin-layer declarations: HBITMAP -> Bitmap conversion.
// Windows types must not enter common headers (the common layer must keep
// platform macros at 0, see docs/platform-abstraction-design.md §8).
#pragma once

#include <memory>
#include <windows.h>

namespace wingman {
class Bitmap;
}

namespace wingman::platform::win {

std::unique_ptr<Bitmap> bitmapFromHBITMAP(HBITMAP hbitmap);

} // namespace wingman::platform::win
