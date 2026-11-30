#include "wingman/agentcore/event_buffer.hpp"

#include <chrono>

namespace wingman::runtime {

EventBuffer& EventBuffer::instance() {
	static EventBuffer buffer;
	return buffer;
}

void EventBuffer::push(std::string method, nlohmann::json payload) {
	const auto now = std::chrono::system_clock::now();
	const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
		now.time_since_epoch()).count();

	IpcEvent evt;
	evt.method = std::move(method);
	evt.payload = std::move(payload);
	evt.timestamp = static_cast<uint64_t>(ms);

	// Capture the sink and the data to forward first (method has already been moved
	// into evt) and invoke it outside the lock, so a sink that calls back into push
	// cannot deadlock reentrantly.
	RemoteSink sink;
	std::string forwardMethod;
	nlohmann::json forwardPayload;

	{
		std::lock_guard<std::mutex> lock(mutex_);
		events_.emplace_back(std::move(evt));
		while (events_.size() > kMaxEvents) {
			// Fairness: when over capacity, evict high-frequency log.line events first to
			// protect the low-frequency, important ones (trigger.fired /
			// script.state_changed / connection.state_changed).
			bool evicted = false;
			for (auto it = events_.begin(); it != events_.end(); ++it) {
				if (it->method == "log.line") {
					events_.erase(it);
					evicted = true;
					break;
				}
			}
			if (!evicted) {
				events_.pop_front();
			}
			++dropped_;
		}

		if (remoteSink_) {
			sink = remoteSink_;
			forwardMethod = events_.back().method;
			forwardPayload = events_.back().payload;
		}
	}

	// The callback must run outside the lock: if the sink queries size()/drain() or
	// reenters push, calling it under the lock deadlocks immediately (an earlier
	// implementation missed tightening the lock scope here).
	if (sink) {
		sink(forwardMethod, std::move(forwardPayload));
	}
}

std::vector<IpcEvent> EventBuffer::drain(std::size_t max) {
	std::vector<IpcEvent> out;
	std::lock_guard<std::mutex> lock(mutex_);
	const std::size_t n = std::min(max, events_.size());
	out.reserve(n);
	for (std::size_t i = 0; i < n; ++i) {
		out.push_back(std::move(events_.front()));
		events_.pop_front();
	}
	return out;
}

void EventBuffer::clear() {
	std::lock_guard<std::mutex> lock(mutex_);
	events_.clear();
}

std::size_t EventBuffer::size() const {
	std::lock_guard<std::mutex> lock(mutex_);
	return events_.size();
}

std::size_t EventBuffer::dropped() const {
	std::lock_guard<std::mutex> lock(mutex_);
	return dropped_;
}

void EventBuffer::setRemoteSink(RemoteSink sink) {
	std::lock_guard<std::mutex> lock(mutex_);
	remoteSink_ = std::move(sink);
}

} // namespace wingman::runtime
