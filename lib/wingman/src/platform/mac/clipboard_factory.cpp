// macOS implementation: Cocoa clipboard backend assembly
#include "platform/clipboard_factory.hpp"
#include "wingman/platform/iclipboard.hpp"

namespace wingman::platform::mac {
std::unique_ptr<IClipboard> createCocoaClipboard();
}

namespace wingman::platform {

std::unique_ptr<IClipboard> createPlatformClipboard() {
    // The Cocoa factory calls initialize() internally (idempotent); a null return degrades to Null at the assembly site
    return mac::createCocoaClipboard();
}

} // namespace wingman::platform
