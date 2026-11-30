#pragma once

#include <cstdint>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace wingman::runtime {

/// A single event delivered to the GUI over local IPC.
struct IpcEvent {
	std::string method;        ///< Event type, e.g. "log.line" / "trigger.fired" / "screenshot.frame"
	nlohmann::json payload;    ///< Event payload
	uint64_t timestamp = 0;    ///< Epoch timestamp in milliseconds

	nlohmann::json toJson() const {
		return {
			{"method", method},
			{"payload", payload},
			{"timestamp", timestamp},
		};
	}
};

/// Thread-safe event buffer.
///
/// Runtime subsystems (log sinks, triggers, screenshots) push events in, and the GUI
/// pulls and clears them via the `events.drain` RPC. A pull model is used instead of
/// active pushing, so the Rust IPC client needs no async read loop (which would risk
/// frame misalignment with blocking IO on Windows).
class EventBuffer {
public:
	/// Buffer capacity limit; the oldest events are dropped once exceeded.
	static constexpr std::size_t kMaxEvents = 1000;

	static EventBuffer& instance();

	/// Append an event (thread-safe).
	void push(std::string method, nlohmann::json payload);

	/// Pull and remove up to max events (thread-safe).
	std::vector<IpcEvent> drain(std::size_t max = 500);

	/// Clear the buffer.
	void clear();

	/// Current number of buffered events (thread-safe, approximate).
	std::size_t size() const;

	/// Cumulative count of events dropped due to the capacity limit.
	std::size_t dropped() const;

	/// Register a remote forwarding sink: invoked on every push (outside the lock) to
/// forward events to the Go server. The sink decides which methods to forward (to
/// avoid pushing every high-frequency log.line event to the server).
	using RemoteSink = std::function<void(const std::string& method, const nlohmann::json& payload)>;
	void setRemoteSink(RemoteSink sink);

private:
	EventBuffer() = default;
	EventBuffer(const EventBuffer&) = delete;
	EventBuffer& operator=(const EventBuffer&) = delete;

	mutable std::mutex mutex_;
	std::deque<IpcEvent> events_;
	std::size_t dropped_ = 0;
	RemoteSink remoteSink_;
};

} // namespace wingman::runtime
