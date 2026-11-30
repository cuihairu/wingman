#pragma once
#include <gtest/gtest.h>

#include "wingman/script/iscript_engine.hpp"
#include "wingman/event.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <thread>

namespace wingman {
namespace script {
namespace modules {

ModuleDescriptor createTaskModule();

} // namespace modules
} // namespace script
} // namespace wingman

using namespace wingman::script;
using namespace wingman::script::modules;


inline ModuleDescriptor::FunctionEntry findTaskFunction(const ModuleDescriptor& mod, const std::string& name) {
	for (const auto& fn : mod.functions) {
		if (fn.name == name) {
			return fn;
		}
	}
	return {};
}

// Poll until a predicate becomes true (within the deadline) instead of a fixed sleep, to absorb timing noise on shared machines
inline bool spinUntil(const std::function<bool()>& pred, int timeoutMs = 2000) {
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
	while (std::chrono::steady_clock::now() < deadline) {
		if (pred()) return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	return pred();
}

// Poll until the task reaches the given state (the async worker cleanup may remove the registry entry,
// so return the last observed value on timeout for the caller to decide)
inline std::string waitForTaskStatus(const ModuleDescriptor::FunctionEntry& status, const ScriptValue& taskId,
	const std::string& expected, int timeoutMs = 2000) {
	std::string last;
	spinUntil([&] {
		last = status({taskId}).asString();
		return last == expected;
	}, timeoutMs);
	return last;
}


