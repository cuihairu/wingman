// Linux implementation: X11 clipboard backend assembly
#include "platform/clipboard_factory.hpp"
#include "wingman/platform/iclipboard.hpp"

// gcc defines `linux` as 1 on Linux (legacy macro); undo it before the namespace (same as x11_factory.cpp)
#undef linux

namespace wingman::platform::linux {
std::unique_ptr<IClipboard> createX11Clipboard();
}

namespace wingman::platform {

std::unique_ptr<IClipboard> createPlatformClipboard() {
    // The X11Clipboard factory already calls initialize() internally; without
    // DISPLAY or xclip it degrades gracefully on its own, and returning null
    // makes the assembly fall back to Null (consistent semantics)
    return linux::createX11Clipboard();
}

} // namespace wingman::platform
