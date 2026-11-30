// gcc defines `linux` as 1 on Linux (legacy macro); namespace qualification needs undo
// (same as x11_factory.cpp)
#if defined(linux)
#undef linux
#endif

#include "platform/filewatcher_factory.hpp"
#include <spdlog/spdlog.h>

namespace wingman::platform::linux {
std::unique_ptr<IFileWatcher> createInotifyFileWatcher();
}

namespace wingman::platform {

std::unique_ptr<IFileWatcher> createPlatformFileWatcher() {
    auto watcher = linux::createInotifyFileWatcher();
    if (!watcher || !watcher->getBackendInfo().isInitialized) {
        spdlog::error("[FileWatcher] Failed to initialize Linux inotify file watcher");
    }
    return watcher;
}

} // namespace wingman::platform
