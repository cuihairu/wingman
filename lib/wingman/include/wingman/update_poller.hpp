#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

#include "wingman/update.hpp"

namespace wingman {

// Update poller (the "runtime polling trigger" half of ROADMAP M8.1).
//
// Owns a worker thread for periodic polling: checkUpdateLatest goes over HTTP and can wait up to
// the transport timeout, so it must never block the local IPC handler thread. The GUI triggers
// immediate actions via the update.check / update.download RPCs; the poller runs them on the worker
// and delivers state through onStateChanged (the runtime forwards it to EventBuffer, and the GUI
// pulls it via events.drain).
//
// Safety policy: artifacts are only downloaded to a local directory and sha256-verified (verify
// before naming, guaranteed by downloadUpdateArtifact); this component never executes or replaces
// its own process -- silent self-replacement is a native platform behavior that needs separate
// acceptance testing in a real desktop session, see docs/development-todo.md.

// Transport injection points. Signatures match the corresponding functions in update.hpp so the
// default implementations can be bound directly.
using UpdateCheckFn =
    std::function<bool(const std::string& baseUrl,
                       const std::string& channel,
                       const std::string& platform,
                       const std::string& arch,
                       UpdateManifest& out)>;
using UpdateDownloadFn = std::function<bool(const std::string& url,
                                            const std::string& destPath,
                                            const std::string& sha256Hex)>;

struct UpdatePollConfig {
    // HTTP API base URL of the Go server (e.g. http://192.168.1.10:9527).
    // Empty = update feature disabled (pollOnce always returns false with a readable error).
    std::string baseUrl;
    std::string channel = "stable";
    // Empty platform/arch uses the server default (stable/windows/amd64).
    std::string platform;
    std::string arch;
    // Currently running version (WINGMAN_VERSION), used to compare against the manifest.
    std::string localVersion;
    // Directory where verified artifacts are written.
    std::string downloadDir;
    // Polling interval (seconds). Values < 60 clamp to 60 to avoid pointless server load.
    int pollIntervalSeconds = 3600;
    UpdateCheckFn checkFn;
    UpdateDownloadFn downloadFn;
};

// Visible state of one poll/download cycle. toJson() is returned directly to the GUI by the RPC
// handler.
struct UpdateStatus {
    bool enabled = false;      // baseUrl is configured
    bool available = false;    // a newer version exists and has not been downloaded yet
    bool downloading = false;  // download in progress (GUI re-entry guard)
    bool downloaded = false;   // artifact verified and written to disk
    std::string localVersion;
    UpdateManifest candidate;
    std::string downloadPath;
    int64_t lastCheckMs = 0;  // epoch milliseconds; 0 = never checked
    std::string lastError;

    nlohmann::json toJson() const;
};

// State-change callback: fires only when the (available, downloaded, candidate.version, lastError)
// combination changes, to avoid emitting an event every polling cycle.
using UpdateStateCallback = std::function<void(const UpdateStatus&)>;

class UpdatePoller {
public:
    explicit UpdatePoller(UpdatePollConfig cfg);
    ~UpdatePoller();

    UpdatePoller(const UpdatePoller&) = delete;
    UpdatePoller& operator=(const UpdatePoller&) = delete;

    // Starts periodic polling. Repeated calls are no-ops; start() may be called again after
    // stop().
    bool start();
    void stop();
    bool isRunning() const { return running_.load(); }

    // Requests an immediate check (executed on the worker thread, never blocks the caller).
    void requestCheck();
    // Requests a download of the current candidate (executed on the worker thread, never blocks
    // the caller).
    void requestDownload();

    void setOnStateChanged(UpdateStateCallback cb);

    // The core worker logic below is public so unit tests can assert the state machine directly
    // without a network.
    bool pollOnce();
    bool downloadCandidate();

    // Resets to the initial state (used on config change / hot rebuild).
    void reset();

    UpdateStatus status() const;
    const UpdatePollConfig& config() const { return cfg_; }

    static int64_t nowMs();

private:
    void loop();
    void emitChange();
    std::string reportKey() const;
    void setError(const std::string& msg);

    UpdatePollConfig cfg_;
    mutable std::mutex mutex_;
    UpdateStatus status_;

    std::thread worker_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopRequested_{false};
    std::mutex wakeMutex_;
    std::condition_variable wake_;
    std::atomic<bool> checkRequested_{false};
    std::atomic<bool> downloadRequested_{false};

    UpdateStateCallback onStateChanged_;
    std::string lastReportKey_;
};

// Resolves the manifest url (the server returns a relative path such as
// /api/v1/update/download/1) into an absolute address; values already starting with http(s)
// are returned unchanged.
std::string resolveArtifactUrl(const std::string& baseUrl, const std::string& url);

// Picks a local file name for the candidate artifact: prefers manifest.fileName, then the last
// path segment of the url, then falls back to wingman-<version>. Only the final segment is used,
// with empty parts, dots and path separators stripped, so nothing can be written outside
// downloadDir.
std::string artifactFileName(const UpdateManifest& m, const std::string& fallbackVersion);

} // namespace wingman
