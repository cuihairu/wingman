#ifdef __APPLE__

#include "wingman/platform/ifilewatcher.hpp"
#include <CoreServices/CoreServices.h>
#include <dispatch/dispatch.h>
#include <spdlog/spdlog.h>
#include <thread>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace wingman::platform::mac {

class FSEventsFileWatcher : public IFileWatcher {
public:
    FSEventsFileWatcher() = default;
    ~FSEventsFileWatcher() override { shutdown(); }

    bool initialize() override {
        initialized_ = true;
        return true;
    }

    void shutdown() override {
        // Remove entries under the lock, stop streams outside it (same pattern as the
        // win32/inotify callback paths: keep the critical section short; in-flight
        // callbacks hold the payload via the control block's shared_ptr copy,
        // so they do not depend on the map staying alive)
        std::vector<std::pair<uint64_t, WatchInfo>> retired;
        {
            std::lock_guard lock(mutex_);
            for (auto& [id, info] : watches_) {
                retired.emplace_back(id, std::move(info));
            }
            watches_.clear();
            initialized_ = false;
        }
        for (auto& [id, info] : retired) {
            releaseStream(info.stream, info.queue, info.context);
        }
    }

    uint64_t watch(const std::string& path, bool recursive, FileChangeCallback callback) override {
        if (!initialized_) return 0;

        CFStringRef cfPath = CFStringCreateWithCString(nullptr, path.c_str(), kCFStringEncodingUTF8);
        CFArrayRef pathsToWatch = CFArrayCreate(nullptr, (const void**)&cfPath, 1, nullptr);

        uint64_t id = nextId_++;

        // Callback payload control block: the CF callback only gets a void*, so the payload's
        // lifetime must be decoupled from the watches_ map -- a heap-allocated shared_ptr holder
        // is deleted by the unwatch side (deleting only the holder); in-flight callbacks have
        // already copied the shared_ptr, whose refcount keeps the payload alive until the callback returns.
        auto context = std::make_shared<CallbackContext>();
        context->watchId = id;
        context->callback = std::move(callback);
        auto* contextHolder = new std::shared_ptr<CallbackContext>(std::move(context));

        FSEventStreamContext ctx{};
        ctx.info = contextHolder;

        FSEventStreamRef stream = FSEventStreamCreate(
            nullptr,
            &FSEventsFileWatcher::eventCallback,
            &ctx,
            pathsToWatch,
            kFSEventStreamEventIdSinceNow,
            0.5,  // latency in seconds
            kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagNoDefer
        );

        CFRelease(pathsToWatch);
        CFRelease(cfPath);

        if (!stream) {
            spdlog::error("FSEventsFileWatcher: FSEventStreamCreate failed for {}", path);
            delete contextHolder;
            return 0;
        }

        // Dedicated serial queue per stream: event callbacks are strictly serial (event order
        // preserved) and never interleave concurrently with other streams' callbacks.
        // The queue is owned by the stream; releaseStream is responsible for releasing it.
        dispatch_queue_t queue = dispatch_queue_create("wingman.fsevents.watch", DISPATCH_QUEUE_SERIAL);
        FSEventStreamSetDispatchQueue(stream, queue);

        if (!FSEventStreamStart(stream)) {
            spdlog::error("FSEventsFileWatcher: FSEventStreamStart failed for {}", path);
            FSEventStreamInvalidate(stream);
            FSEventStreamRelease(stream);
            dispatch_release(queue);
            delete contextHolder;
            return 0;
        }

        std::lock_guard lock(mutex_);
        watches_[id] = {path, recursive, stream, queue, contextHolder};
        return id;
    }

    bool unwatch(uint64_t watchId) override {
        WatchInfo retired;
        {
            std::lock_guard lock(mutex_);
            auto it = watches_.find(watchId);
            if (it == watches_.end()) return false;
            retired = std::move(it->second);
            watches_.erase(it);
        }
        releaseStream(retired.stream, retired.queue, retired.context);
        return true;
    }

    size_t unwatchPath(const std::string& path) override {
        std::vector<WatchInfo> retired;
        {
            std::lock_guard lock(mutex_);
            for (auto it = watches_.begin(); it != watches_.end();) {
                if (it->second.path == path) {
                    retired.push_back(std::move(it->second));
                    it = watches_.erase(it);
                } else {
                    ++it;
                }
            }
        }
        for (auto& info : retired) {
            releaseStream(info.stream, info.queue, info.context);
        }
        return retired.size();
    }

    size_t getWatchCount() const override {
        std::lock_guard lock(mutex_);
        return watches_.size();
    }

    bool hasWatches() const override {
        std::lock_guard lock(mutex_);
        return !watches_.empty();
    }

    std::string getBackendName() const override { return "FSEvents"; }
    BackendInfo getBackendInfo() const override {
        return {"FSEvents", "1.0", initialized_, "macOS FSEvents file watcher"};
    }

private:
    bool initialized_ = false;
    std::atomic<uint64_t> nextId_{1};

    // CF callback payload (handed off by watch() via the control block, held by the
    // callback through a shared_ptr copy)
    struct CallbackContext {
        uint64_t watchId = 0;
        FileChangeCallback callback;
    };

    struct WatchInfo {
        std::string path;
        bool recursive;
        FSEventStreamRef stream = nullptr;
        dispatch_queue_t queue = nullptr;
        std::shared_ptr<CallbackContext>* context = nullptr;  // heap-allocated control block holder (callback payload here)
    };

    mutable std::mutex mutex_;
    std::unordered_map<uint64_t, WatchInfo> watches_;

    static uint64_t nowMilliseconds() {
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(now).count()
        );
    }

    // Stop and release the stream (called outside the lock). After Release, in-flight
    // callbacks already hold a shared_ptr copy of the payload; the delete here destroys
    // only the control block holder, not the payload itself.
    static void releaseStream(FSEventStreamRef stream, dispatch_queue_t queue,
                              std::shared_ptr<CallbackContext>* context) {
        if (stream) {
            FSEventStreamStop(stream);
            FSEventStreamInvalidate(stream);
            FSEventStreamRelease(stream);
        }
        if (queue) {
            dispatch_release(queue);
        }
        delete context;
    }

    static void eventCallback(
        ConstFSEventStreamRef /*streamRef*/,
        void* clientCallBackInfo,
        size_t numEvents,
        void* eventPaths,
        const FSEventStreamEventFlags eventFlags[],
        const FSEventStreamEventId /*eventIds*/[])
    {
        auto* holder = static_cast<std::shared_ptr<CallbackContext>*>(clientCallBackInfo);
        if (!holder || !*holder) return;
        // Take a copy that stays alive: even after the unwatch/shutdown side deletes the
        // control block holder, this callback still holds a valid payload
        std::shared_ptr<CallbackContext> context = *holder;

        auto** paths = static_cast<char**>(eventPaths);
        const uint64_t timestamp = nowMilliseconds();

        for (size_t i = 0; i < numEvents; i++) {
            FileChange change;
            change.path = paths[i] ? paths[i] : "";
            change.timestamp = timestamp;

            if (eventFlags[i] & kFSEventStreamEventFlagItemCreated) change.type = FileChangeType::Added;
            else if (eventFlags[i] & kFSEventStreamEventFlagItemRemoved) change.type = FileChangeType::Removed;
            else if (eventFlags[i] & kFSEventStreamEventFlagItemModified) change.type = FileChangeType::Modified;
            else if (eventFlags[i] & kFSEventStreamEventFlagItemRenamed) {
                change.type = (eventFlags[i] & kFSEventStreamEventFlagItemCreated)
                    ? FileChangeType::RenamedNew : FileChangeType::RenamedOld;
            }

            if (context->callback) {
                try {
                    context->callback(change);
                } catch (const std::exception& e) {
                    spdlog::error("FSEventsFileWatcher: callback exception: {}", e.what());
                } catch (...) {
                    spdlog::error("FSEventsFileWatcher: callback exception (unknown)");
                }
            }
        }
    }
};

// Factory export: the facade consumes it via a forward declaration (no public header,
// same pattern as the linux x11_factory).
std::unique_ptr<IFileWatcher> createFSEventsFileWatcher() {
    auto watcher = std::unique_ptr<IFileWatcher>(new FSEventsFileWatcher());
    watcher->initialize();
    return watcher;
}

} // namespace wingman::platform::mac

#endif // __APPLE__
