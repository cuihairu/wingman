#include "wingman/script/iscript_engine.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace wingman {
namespace script {
namespace modules {

namespace {

using Clock = std::chrono::steady_clock;

// Global timer service: a single worker thread keeps time and invokes script
// callbacks on the timer thread when they come due. Python callbacks are
// naturally cross-thread safe via the GIL wrapper (see python_marshal.cpp);
// Lua callbacks are not thread-safe — same existing exposure as event.on plus
// background-thread emit, left to the script author to be aware of.
// Follows filewatcher's "detach the entry under the lock, invoke outside the
// lock" pattern: callbacks run without holding the lock.
class TimerService {
public:
	static TimerService& instance() {
		static TimerService service;
		return service;
	}

	// intervalMs > 0 means a periodic timer, otherwise one-shot
	uint64_t start(int64_t delayMs, int64_t intervalMs, ScriptValue::CallableFunc callback) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (stopping_) return 0;
		uint64_t id = nextId_++;
		timers_[id] = Entry{Clock::now() + std::chrono::milliseconds(delayMs), intervalMs,
		                    std::move(callback)};
		cond_.notify_all(); // the new timer may be earlier than the deadline currently awaited
		return id;
	}

	bool cancel(uint64_t id) {
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (timers_.erase(id) == 0) return false;
		}
		cond_.notify_all(); // the waiting thread recomputes the earliest deadline after waking
		return true;
	}

	size_t clearAll() {
		std::lock_guard<std::mutex> lock(mutex_);
		size_t n = timers_.size();
		timers_.clear();
		cond_.notify_all();
		return n;
	}

	size_t count() {
		std::lock_guard<std::mutex> lock(mutex_);
		return timers_.size();
	}

	bool exists(uint64_t id) {
		std::lock_guard<std::mutex> lock(mutex_);
		return timers_.count(id) > 0;
	}

private:
	struct Entry {
		Clock::time_point deadline;
		int64_t intervalMs; // 0 = one-shot
		ScriptValue::CallableFunc callback;
	};

	TimerService() : worker_([this] { run(); }) {}

	~TimerService() {
		{
			std::lock_guard<std::mutex> lock(mutex_);
			stopping_ = true;
			timers_.clear(); // drop pending callbacks so process exit never touches a destroyed script engine
		}
		cond_.notify_all();
		if (worker_.joinable()) worker_.join();
	}

	void run() {
		std::unique_lock<std::mutex> lock(mutex_);
		while (!stopping_) {
			if (timers_.empty()) {
				cond_.wait(lock, [this] { return stopping_ || !timers_.empty(); });
				continue;
			}

			// Find the earliest-deadline entry (timers are few, a linear scan is enough)
			auto earliest = timers_.begin();
			for (auto it = timers_.begin(); it != timers_.end(); ++it) {
				if (it->second.deadline < earliest->second.deadline) earliest = it;
			}
			uint64_t id = earliest->first;
			Clock::time_point deadline = earliest->second.deadline;

			cond_.wait_until(lock, deadline, [this, id, deadline] {
				return stopping_ || !timers_.count(id) || timers_[id].deadline != deadline;
			});
			if (stopping_) break;

			auto it = timers_.find(id);
			if (it == timers_.end() || it->second.deadline > Clock::now()) {
				continue; // canceled, or woken early by a newer earlier timer
			}

			// Due: detach one-shots; reschedule periodic ones (reset the base when
			// too far behind, avoiding a catch-up storm)
			ScriptValue::CallableFunc callback = it->second.callback;
			int64_t intervalMs = it->second.intervalMs;
			if (intervalMs > 0) {
				Clock::time_point next = it->second.deadline + std::chrono::milliseconds(intervalMs);
				if (next <= Clock::now()) next = Clock::now() + std::chrono::milliseconds(intervalMs);
				it->second.deadline = next;
			} else {
				timers_.erase(it);
			}

			lock.unlock();
			try {
				callback({});
			} catch (const std::exception& e) {
				spdlog::warn("[timer] callback exception for timer {}: {}", id, e.what());
			} catch (...) {
				spdlog::warn("[timer] callback unknown exception for timer {}", id);
			}
			lock.lock();
		}
	}

	std::mutex mutex_;
	std::condition_variable cond_;
	std::unordered_map<uint64_t, Entry> timers_;
	uint64_t nextId_ = 1;
	bool stopping_ = false;
	std::thread worker_;
};

// Shared logic for parsing (ms, callback) from ScriptValue args; returns false on failure
bool parseTimerArgs(const std::vector<ScriptValue>& args, int64_t& ms,
                    ScriptValue::CallableFunc& callback) {
	if (args.size() < 2) return false;
	if (!args[1].isCallable()) return false;
	ms = std::max<int64_t>(0, args[0].asInt());
	callback = args[1].callableVal;
	return true;
}

} // namespace

// Cleanup function for global state (called during engine shutdown)
void cleanupTimerModule() {
	TimerService::instance().clearAll();
}

ModuleDescriptor createTimerModule() {
	ModuleDescriptor mod;
	mod.name = "timer";

	// after(ms: int, callback: function) -> timerId:int (one-shot, fires once when due)
	mod.functions.push_back({"after", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		int64_t ms;
		ScriptValue::CallableFunc callback;
		if (!parseTimerArgs(args, ms, callback)) {
			spdlog::warn("[timer] after requires (ms:int, callback:function)");
			return ScriptValue::fromInt(0);
		}
		return ScriptValue::fromInt(static_cast<int64_t>(
			TimerService::instance().start(ms, 0, std::move(callback))));
	}, "ms:int, callback:function -> timerId:int"});

	// every(ms: int, callback: function) -> timerId:int (periodic, until clearTimer)
	mod.functions.push_back({"every", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		int64_t ms;
		ScriptValue::CallableFunc callback;
		if (!parseTimerArgs(args, ms, callback)) {
			spdlog::warn("[timer] every requires (ms:int, callback:function)");
			return ScriptValue::fromInt(0);
		}
		return ScriptValue::fromInt(static_cast<int64_t>(
			TimerService::instance().start(ms, ms > 0 ? ms : 1, std::move(callback))));
	}, "ms:int, callback:function -> timerId:int"});

	mod.functions.push_back({"setTimeout", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		int64_t ms;
		ScriptValue::CallableFunc callback;
		if (!parseTimerArgs(args, ms, callback)) return ScriptValue::fromInt(0);
		return ScriptValue::fromInt(static_cast<int64_t>(
			TimerService::instance().start(ms, 0, std::move(callback))));
	}, "ms:int, callback:function -> timerId:int"});

	mod.functions.push_back({"setInterval", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		int64_t ms;
		ScriptValue::CallableFunc callback;
		if (!parseTimerArgs(args, ms, callback)) return ScriptValue::fromInt(0);
		return ScriptValue::fromInt(static_cast<int64_t>(
			TimerService::instance().start(ms, ms > 0 ? ms : 1, std::move(callback))));
	}, "ms:int, callback:function -> timerId:int"});

	// clearTimer(timerId: int) -> bool (cancel a one-shot or periodic timer)
	mod.functions.push_back({"clearTimer", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.empty()) return ScriptValue::fromBool(false);
		return ScriptValue::fromBool(TimerService::instance().cancel(
			static_cast<uint64_t>(args[0].asInt())));
	}, "timerId:int -> bool"});

	mod.functions.push_back({"cancel", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.empty()) return ScriptValue::fromBool(false);
		return ScriptValue::fromBool(TimerService::instance().cancel(
			static_cast<uint64_t>(args[0].asInt())));
	}, "timerId:int -> bool"});

	mod.functions.push_back({"clearTimeout", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.empty()) return ScriptValue::fromBool(false);
		return ScriptValue::fromBool(TimerService::instance().cancel(
			static_cast<uint64_t>(args[0].asInt())));
	}, "timerId:int -> bool"});

	mod.functions.push_back({"clearInterval", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.empty()) return ScriptValue::fromBool(false);
		return ScriptValue::fromBool(TimerService::instance().cancel(
			static_cast<uint64_t>(args[0].asInt())));
	}, "timerId:int -> bool"});

	mod.functions.push_back({"exists", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.empty()) return ScriptValue::fromBool(false);
		return ScriptValue::fromBool(TimerService::instance().exists(
			static_cast<uint64_t>(args[0].asInt())));
	}, "timerId:int -> bool"});

	mod.functions.push_back({"count", [](const std::vector<ScriptValue>&) -> ScriptValue {
		return ScriptValue::fromInt(static_cast<int64_t>(TimerService::instance().count()));
	}, "() -> int"});

	// clearAll() -> int (clear all pending timers, return the number cleared)
	mod.functions.push_back({"clearAll", [](const std::vector<ScriptValue>&) -> ScriptValue {
		return ScriptValue::fromInt(static_cast<int64_t>(TimerService::instance().clearAll()));
	}, "() -> int"});

	// sleep(ms: int) -> nil (block the current script thread synchronously; thread-safe for Lua/Python)
	mod.functions.push_back({"sleep", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		int64_t ms = args.empty() ? 0 : std::max<int64_t>(0, args[0].asInt());
		std::this_thread::sleep_for(std::chrono::milliseconds(ms));
		return ScriptValue::null();
	}, "ms:int -> nil"});

	return mod;
}

} // namespace modules
} // namespace script
} // namespace wingman
