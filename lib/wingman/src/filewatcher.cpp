#include "wingman/filewatcher.hpp"
#include "platform/filewatcher_factory.hpp"
#include <memory>

namespace wingman {

// ========== FileWatcher Implementation ==========

// Platform backend selection is confined to the per-platform factory files
// (src/platform/<os>/filewatcher_factory.cpp); this file stays free of platform
// macros (thin-layer discipline, docs/platform-abstraction-design.md §8).
platform::IFileWatcher& FileWatcher::instance() {
    static std::unique_ptr<platform::IFileWatcher> instance = [] {
        return platform::createPlatformFileWatcher();
    }();
    return *instance;
}

// ========== Convenience Static Methods ==========

uint64_t FileWatcher::watch(const std::string& path,
                            std::function<void(const platform::FileChange&)> callback,
                            bool recursive) {
    return instance().watch(path, recursive, callback);
}

bool FileWatcher::unwatch(uint64_t watchId) {
    return instance().unwatch(watchId);
}

size_t FileWatcher::unwatchPath(const std::string& path) {
    return instance().unwatchPath(path);
}

size_t FileWatcher::getWatchCount() {
    return instance().getWatchCount();
}

bool FileWatcher::hasWatches() {
    return instance().hasWatches();
}

} // namespace wingman
