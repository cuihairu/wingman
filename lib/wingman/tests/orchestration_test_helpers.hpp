#pragma once

#include <gtest/gtest.h>

#include "wingman/script/iscript_engine.hpp"
#include "wingman/event.hpp"
#include "wingman/process.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace wingman {
namespace script {
namespace modules {

ModuleDescriptor createOrchestrationModule();

} // namespace modules
} // namespace script
} // namespace wingman

using namespace wingman::script;
using namespace wingman::script::modules;

namespace {

ModuleDescriptor::FunctionEntry findFn(const ModuleDescriptor& mod, const std::string& name) {
	for (const auto& fn : mod.functions) {
		if (fn.name == name) {
			return fn;
		}
	}
	return {};
}

// Poll until the predicate is true (within the deadline), replacing a fixed sleep to absorb shared-machine load timing
bool spinUntil(const std::function<bool()>& pred, int timeoutMs = 5000) {
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
	while (std::chrono::steady_clock::now() < deadline) {
		if (pred()) return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	return pred();
}

// Event recorder: task callables run on the scheduler thread, logging is mutex-protected
struct EventLog {
	void push(const std::string& event) {
		std::lock_guard<std::mutex> lock(mutex_);
		events_.push_back(event);
	}
	std::vector<std::string> snapshot() const {
		std::lock_guard<std::mutex> lock(mutex_);
		return events_;
	}
	size_t count(const std::string& event) const {
		std::lock_guard<std::mutex> lock(mutex_);
		size_t n = 0;
		for (const auto& e : events_) {
			if (e == event) ++n;
		}
		return n;
	}
	size_t index(const std::string& event) const {
		std::lock_guard<std::mutex> lock(mutex_);
		for (size_t i = 0; i < events_.size(); ++i) {
			if (events_[i] == event) return i;
		}
		return events_.size();
	}

private:
	mutable std::mutex mutex_;
	std::vector<std::string> events_;
};

// Gets a task status from a workflow snapshot (get_workflow returns an object; look up by id)
std::string taskStatus(const ScriptValue& workflow, const std::string& taskId) {
	const ScriptValue* tasks = workflow.get("tasks");
	if (!tasks || !tasks->isArray()) return "";
	for (size_t i = 0; i < tasks->size(); ++i) {
		const ScriptValue& t = tasks->at(i);
		const ScriptValue* id = t.get("id");
		const ScriptValue* status = t.get("status");
		if (id && status && id->isString() && id->asString() == taskId) {
			return status->asString();
		}
	}
	return "";
}

// Thread-safe callable factory (called on the Scheduler thread; tests use
// fromCallable with threadSafe=true to simulate Python callables)
ScriptValue callable(std::function<ScriptValue()> body) {
	return ScriptValue::fromCallable([body](const std::vector<ScriptValue>&) -> ScriptValue {
		return body();
	}, true);
}

// Force-resolves resident workers on scope exit (including early returns on assertion failure) —
// the static WorkflowManager destructor joins all workers, and a hang would mask the real failure
struct ScopedFlag {
	std::atomic<bool>& flag;
	explicit ScopedFlag(std::atomic<bool>& f) : flag(f) {}
	~ScopedFlag() { flag = true; }
};

} // namespace
