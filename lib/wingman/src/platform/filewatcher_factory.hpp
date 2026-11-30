// Thin factory interface for the platform file watcher: each platform directory
// exports createPlatformFileWatcher() (which performs initialize internally,
// along with failure fallback/logging, matching the semantics of the historical
// ifdef branches).
// Platform branching is consolidated by CMake selecting sources per directory;
// this header and its call sites keep zero platform macros
// (thin-layer discipline, see docs/platform-abstraction-design.md §8).
#pragma once

#include <memory>
#include "wingman/platform/ifilewatcher.hpp"

namespace wingman::platform {

// Fallback implementation (used when no platform backend exists or the factory fails)
class NullFileWatcher final : public IFileWatcher {
public:
    bool initialize() override { return true; }
    void shutdown() override {}

    uint64_t watch(const std::string&, bool, FileChangeCallback) override { return 0; }
    bool unwatch(uint64_t) override { return false; }
    size_t unwatchPath(const std::string&) override { return 0; }

    size_t getWatchCount() const override { return 0; }
    bool hasWatches() const override { return false; }

    std::string getBackendName() const override { return "Null"; }
    BackendInfo getBackendInfo() const override {
        return BackendInfo{"Null", "1.0", true, "No-op file watcher backend"};
    }
};

std::unique_ptr<IFileWatcher> createPlatformFileWatcher();

} // namespace wingman::platform
