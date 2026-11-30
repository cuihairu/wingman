#pragma once

// Task core: single-task execution semantics shared by the task and orchestration
// modules (state machine, timeout monitoring, retry backoff, cooperative cancel).
// Extracted verbatim from task_module.cpp, behavior preserved exactly, with only
// the Options::emitEvents gate added (workflow tasks turn off task.* event
// emission—flow-level status events are a later batch item).
//
// Threading contract: Task methods self-lock and may be called from any thread;
// the thread-safety of the work_ callable is the caller's responsibility (the
// task module async path and orchestration submission both gate on
// callableThreadSafe).

#include "wingman/event.hpp"
#include "wingman/script/iscript_engine.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace wingman {
namespace script {
namespace modules {
namespace task_core {

// Task status enum
enum class TaskStatus {
	pending,
	running,
	paused,
	succeeded,
	failed,
	canceled,
	timeout
};

inline const char* taskStatusToString(TaskStatus status) {
	switch (status) {
	case TaskStatus::pending: return "pending";
	case TaskStatus::running: return "running";
	case TaskStatus::paused: return "paused";
	case TaskStatus::succeeded: return "succeeded";
	case TaskStatus::failed: return "failed";
	case TaskStatus::canceled: return "canceled";
	case TaskStatus::timeout: return "timeout";
	default: return "unknown";
	}
}

// Terminal status check (caller holds Task::mutex_)
inline bool isTerminalStatus(TaskStatus status) {
	return status == TaskStatus::succeeded || status == TaskStatus::failed ||
		status == TaskStatus::canceled || status == TaskStatus::timeout;
}

// Task implementation
class Task {
public:
	struct Options {
		int timeoutMs = 30000;
		int maxRetries = 0;
		int backoffMs = 500;
		float backoffFactor = 2.0f;
		nlohmann::json metadata;
		bool async = false;  // Execute in background thread (default: false for Lua safety)
		bool emitEvents = true;  // task.* event emission gate (orchestration tasks set false)
	};

	Task(std::string id, ScriptValue::CallableFunc work, Options opts)
		: id_(std::move(id)), work_(std::move(work)), options_(std::move(opts)) {}

	void execute() {
		{
			std::unique_lock<std::mutex> lock(mutex_);
			// Paused after submission but before start: park until resume
			// (or until interrupted by cancel). resume restores the original
			// status from pausedFrom_; a pause before start still resumes to pending
			while (status_ == TaskStatus::paused) {
				cond_.wait(lock);
			}
			// Only pending starts work; canceled/terminal exits; running is re-entry (first call already started)
			if (status_ != TaskStatus::pending) return;
			status_ = TaskStatus::running;
			startTime_ = std::chrono::steady_clock::now();
		}

		emitEvent("task.started");

		// Start timeout monitor thread if timeoutMs > 0
		std::thread timeoutThread;
		if (options_.timeoutMs > 0) {
			timeoutThread = std::thread([this]() {
				std::unique_lock<std::mutex> lock(mutex_);
				auto deadline = std::chrono::steady_clock::now() +
					std::chrono::milliseconds(options_.timeoutMs);
				while (!isTerminalStatus(status_)) {
					// While paused the timeout clock stops: park until unpaused and
					// extend the deadline by the paused duration. The predicate is
					// evaluated before entering the wait, so pause()'s notify is not lost
					if (status_ == TaskStatus::paused) {
						auto parkedAt = std::chrono::steady_clock::now();
						cond_.wait(lock, [this] { return status_ != TaskStatus::paused; });
						deadline += std::chrono::steady_clock::now() - parkedAt;
						continue;
					}
					if (cond_.wait_until(lock, deadline, [this] {
							return isTerminalStatus(status_) || status_ == TaskStatus::paused;
						})) {
						// Terminal status (exit at loop top) or transition into pause (park branch)
						continue;
					}
					// Timeout reached - set status to timeout if still running
					if (status_ == TaskStatus::running) {
						status_ = TaskStatus::timeout;
						// Task::wait sleeps on this cond_; any terminal status set must wake it
						cond_.notify_all();
					}
					return;
				}
				// Task completed (terminal) before timeout
			});
		}

		int attempts = 0;
		while (attempts <= options_.maxRetries) {
			if (isCanceled()) {
				setStatus(TaskStatus::canceled);
				emitEvent("task.canceled");
				if (timeoutThread.joinable()) timeoutThread.join();
				return;
			}

			// Check if already timed out
			if (status() == TaskStatus::timeout) {
				emitEvent("task.timeout");
				if (timeoutThread.joinable()) timeoutThread.join();
				return;
			}

			// Pause checkpoint (between retries): park until resume
			{
				std::unique_lock<std::mutex> lock(mutex_);
				while (status_ == TaskStatus::paused) {
					cond_.wait(lock);
				}
			}
			// Parking may have been interrupted by cancel/timeout: return to loop top
			// to take the existing exits; must not fall into the try to run work
			if (isCanceled() || status() == TaskStatus::timeout) continue;

			try {
				// Execute the work function
				ScriptValue result = work_({});

				{
					std::unique_lock<std::mutex> lock(mutex_);
					// Only set succeeded if status is still running (not timeout/canceled)
					if (status_ == TaskStatus::running) {
						result_ = result;
						status_ = TaskStatus::succeeded;
					} else if (status_ == TaskStatus::paused) {
						// Pause landed while work was executing: hold the completion
						// without recording it, commit after resume; if interrupted
						// by cancel/timeout, discard the result
						while (status_ == TaskStatus::paused) {
							cond_.wait(lock);
						}
						if (status_ == TaskStatus::running) {
							result_ = result;
							status_ = TaskStatus::succeeded;
						}
					}
					// Both Task::wait and timeoutThread sleep on this cond_: the
					// success status set must wake them too, otherwise wait can only
					// idle until its deadline (measured: a 500ms work blocked
					// wait(5000) for the full 5s before it returned true)
					cond_.notify_all();
				}
				// Only emit succeeded event if status is succeeded
				if (status() == TaskStatus::succeeded) {
					emitEvent("task.succeeded");
				} else if (status() == TaskStatus::timeout) {
					emitEvent("task.timeout");
				}
				if (timeoutThread.joinable()) timeoutThread.join();
				return;
			} catch (const std::exception& e) {
				{
					std::lock_guard<std::mutex> lock(mutex_);
					error_ = e.what();
				}
				attempts++;

				if (attempts <= options_.maxRetries) {
					// Backoff before retry
					int backoff = options_.backoffMs *
						static_cast<int>(std::pow(options_.backoffFactor, attempts - 1));
					std::this_thread::sleep_for(std::chrono::milliseconds(backoff));
				}
			} catch (...) {
				{
					std::lock_guard<std::mutex> lock(mutex_);
					error_ = "Unknown exception";
				}
				break;
			}
		}

		// All retries exhausted or error
		setStatus(TaskStatus::failed);
		emitEvent("task.failed");
		if (timeoutThread.joinable()) timeoutThread.join();
	}

	void cancel() {
		bool transitioned = false;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			// A paused task can be canceled directly (wakes parked points, discards the held result)
			if (status_ == TaskStatus::pending || status_ == TaskStatus::running ||
				status_ == TaskStatus::paused) {
				status_ = TaskStatus::canceled;
				transitioned = true;
			}
		}
		cond_.notify_all();
		// Only emit an event when a transition actually happened (cancel on a
		// terminal task must not emit a misleading canceled event)
		if (transitioned) emitEvent("task.canceled");
	}

	// Pause: pending/running -> paused. Cooperative semantics—work already
	// executing cannot be suspended; pause takes effect at lifecycle checkpoints:
	// park before start, hold the result after work completes without recording
	// it, and skip the next attempt between retries; the timeout clock stops
	// while paused.
	bool pause() {
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (status_ != TaskStatus::pending && status_ != TaskStatus::running) return false;
			pausedFrom_ = status_;
			status_ = TaskStatus::paused;
		}
		cond_.notify_all();
		emitEvent("task.paused");
		return true;
	}

	// Resume: paused -> pausedFrom_ (a pause before start resumes to pending,
	// one during execution to running); releases all parked checkpoints (start,
	// result recording, retry)
	bool resume() {
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (status_ != TaskStatus::paused) return false;
			status_ = pausedFrom_;
		}
		cond_.notify_all();
		emitEvent("task.resumed");
		return true;
	}

	// Scheduler-side failure recording (paths where the task fails without ever
	// starting, such as a workflow branch condition evaluation error): only
	// effective in pending state; sets failed and records the error message.
	// Does not go through the work/retry path; semantics match the failure
	// recording inside execute (terminal status wakes waiters).
	bool fail(const std::string& reason) {
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (status_ != TaskStatus::pending) return false;
			status_ = TaskStatus::failed;
			error_ = reason;
		}
		cond_.notify_all();
		emitEvent("task.failed");
		return true;
	}

	TaskStatus status() const {
		std::lock_guard<std::mutex> lock(mutex_);
		return status_;
	}

	ScriptValue result() const {
		std::lock_guard<std::mutex> lock(mutex_);
		return result_;
	}

	std::string error() const {
		std::lock_guard<std::mutex> lock(mutex_);
		return error_;
	}

	nlohmann::json metadata() const {
		std::lock_guard<std::mutex> lock(mutex_);
		return options_.metadata;
	}

	bool wait(int timeoutMs = 30000) {
		auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
		bool timedOut = false;
		TaskStatus cachedStatus;
		nlohmann::json cachedMetadata;
		{
			std::unique_lock<std::mutex> lock(mutex_);
			// paused also counts as unfinished, so keep waiting
			while (status_ == TaskStatus::pending || status_ == TaskStatus::running ||
				status_ == TaskStatus::paused) {
				if (cond_.wait_until(lock, deadline) == std::cv_status::timeout) {
					if (status_ == TaskStatus::pending || status_ == TaskStatus::running) {
						status_ = TaskStatus::timeout;
						timedOut = true;
						cond_.notify_all();
						// Cache status and metadata BEFORE releasing lock
						cachedStatus = status_;
						cachedMetadata = options_.metadata;
						break;
					}
					if (status_ == TaskStatus::paused) {
						// Pause is an explicit action: a waiter that gives up only
						// returns false, does not rewrite the task status, and does not
						// emit a task.timeout event (the task's own timeout clock is
						// still armed)
						return false;
					}
				}
			}
			cachedStatus = status_;
			cachedMetadata = options_.metadata;
		}
		if (timedOut) {
			// Emit event AFTER releasing lock, using cached values
			if (options_.emitEvents) {
				EventHub::instance().emit("task.timeout", {
					{"taskId", id_},
					{"status", taskStatusToString(cachedStatus)},
					{"metadata", cachedMetadata}
				}, "task");
			}
			return false;
		}
		return true;
	}

	const std::string& id() const { return id_; }

	const ScriptValue::CallableFunc& getWork() const { return work_; }
	const Task::Options& getOptions() const { return options_; }

private:
	void setStatus(TaskStatus s) {
		std::lock_guard<std::mutex> lock(mutex_);
		status_ = s;
		cond_.notify_all();
	}

	bool isCanceled() const {
		std::lock_guard<std::mutex> lock(mutex_);
		return status_ == TaskStatus::canceled;
	}

	void emitEvent(const std::string& eventType) {
		if (!options_.emitEvents) return;
		EventHub::instance().emit(eventType, {
			{"taskId", id_},
			{"status", taskStatusToString(status())},
			{"metadata", metadata()}
		}, "task");
	}

	std::string id_;
	ScriptValue::CallableFunc work_;
	Options options_;

	mutable std::mutex mutex_;
	std::condition_variable cond_;

	TaskStatus status_ = TaskStatus::pending;
	// Status before pause: resume restores it (pause before start -> pending;
	// pause during execution -> running). If it always restored running, a
	// "pause+resume completed before the worker starts" would make the execute
	// entry mistake it for re-entry and return immediately, so work would never
	// run and there would be no timeout monitoring.
	TaskStatus pausedFrom_ = TaskStatus::pending;
	ScriptValue result_;
	std::string error_;
	std::chrono::steady_clock::time_point startTime_;
};

} // namespace task_core
} // namespace modules
} // namespace script
} // namespace wingman
