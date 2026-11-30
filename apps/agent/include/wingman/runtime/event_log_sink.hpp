#pragma once

#include "wingman/agentcore/event_buffer.hpp"

#include <spdlog/details/log_msg.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/spdlog.h>

#include <memory>
#include <string>

namespace wingman::runtime {

/// A sink that forwards spdlog logs to EventBuffer (method = "log.line").
///
/// Captures only log output from the runtime process, serving as the data source for the GUI live log panel.
/// Avoid including sensitive information in the payload; this sink is attached alongside the console sink.
class EventLogSink : public spdlog::sinks::base_sink<std::mutex> {
public:
	explicit EventLogSink(std::size_t max_level = static_cast<std::size_t>(spdlog::level::info))
		: max_level_(max_level) {}

protected:
	void sink_it_(const spdlog::details::log_msg& msg) override {
		// spdlog level values: trace=0 < debug=1 < info=2 < warn=3 < err=4.
		// Messages below the configured level (e.g. debug when the floor is info) are not forwarded; the original
		// implementation used `> max_level_`, which inverted the check -- warn/error were all filtered out, so the GUI
		// log panel never received warnings or errors, while low-level noise was let through.
		if (static_cast<std::size_t>(msg.level) < max_level_) {
			return; // Only forward logs at or above the configured level (info/warn/error)
		}

		const auto level_sv = spdlog::level::to_string_view(msg.level);
		std::string text(msg.payload.data(), msg.payload.size());
		// Truncate overly long logs (e.g. accidentally emitted base64/binary) so a single event cannot inflate the bounded EventBuffer.
		if (text.size() > kMaxMessageLen) {
			text.resize(kMaxMessageLen);
			text += "...[truncated]";
		}
		nlohmann::json payload = {
			{"level", std::string(level_sv.data(), level_sv.size())},
			{"message", std::move(text)},
		};
		EventBuffer::instance().push("log.line", std::move(payload));
	}

	void flush_() override {}

private:
	static constexpr std::size_t kMaxMessageLen = 4096;
	std::size_t max_level_;
};

inline std::shared_ptr<spdlog::sinks::sink> createEventLogSink(
	std::size_t max_level = static_cast<std::size_t>(spdlog::level::info)) {
	return std::make_shared<EventLogSink>(max_level);
}

} // namespace wingman::runtime
