#include "wingman/script/iscript_engine.hpp"
#include "wingman/system_watcher.hpp"
#include "wingman/event.hpp"
#include <spdlog/spdlog.h>

namespace wingman {
namespace script {
namespace modules {

// systemwatch module (the process/window legs of the development-todo gap
// "unified event source for process/window/file changes"; file changes are
// provided by the filewatcher module).
// Callbacks fire from the SystemWatcher background polling thread; calling a
// non-thread-safe callable (e.g. Lua) across threads would crash, so access is
// gated by callableThreadSafe (same as the hotkey module).
// Hits are also broadcast via EventHub as "systemwatch.*" (source
// "systemwatch") for native-layer subscription bridging; note these events
// are dispatched synchronously from the background thread, so script-side
// subscribers are subject to the same callableThreadSafe constraint.
ModuleDescriptor createSystemWatchModule() {
	ModuleDescriptor mod;
	mod.name = "systemwatch";

	// processWatch(name?, callback) -> id (0 = failure; empty/omitted name = all processes)
	mod.functions.push_back({"processWatch", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.empty() || !args.back().isCallable()) {
			return ScriptValue::fromInt(0);
		}
		const std::string name =
			(!args[0].isCallable() && args[0].isString()) ? args[0].asString() : "";
		const auto& callable = args.back();
		if (!callable.callableThreadSafe) {
			EventHub::instance().emit("systemwatch.error", {
				{"error", "systemwatch callbacks fire from the background polling thread and need a thread-safe callable (e.g. a Python function). Lua callables are not thread-safe; register the watch from Python instead."}
			}, "systemwatch");
			return ScriptValue::fromInt(0);
		}
		auto callback = callable.callableVal;  // copy; held by the closure
		const uint64_t id = SystemWatcher::defaultInstance().watchProcess(
			name, [callback](const std::string& action, int64_t pid, const std::string& pname) {
				std::unordered_map<std::string, ScriptValue> payload = {
					{"action", ScriptValue::fromString(action)},
					{"pid", ScriptValue::fromInt(pid)},
					{"name", ScriptValue::fromString(pname)},
				};
				EventHub::instance().emit(
					"systemwatch.process",
					{
						{"action", action},
						{"pid", pid},
						{"name", pname},
					},
					"systemwatch");
				try {
					callback({ScriptValue::fromObject(std::move(payload))});
				} catch (const std::exception& e) {
					spdlog::error("[systemwatch] script callback exception: {}", e.what());
				} catch (...) {
					spdlog::error("[systemwatch] script callback unknown exception");
				}
			});
		return ScriptValue::fromInt(static_cast<int64_t>(id));
	}, "name?:string, callback:function -> id:int"});

	// windowWatch(title?, callback) -> id (0 = failure; empty/omitted title = all windows, substring match)
	mod.functions.push_back({"windowWatch", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.empty() || !args.back().isCallable()) {
			return ScriptValue::fromInt(0);
		}
		const std::string title =
			(!args[0].isCallable() && args[0].isString()) ? args[0].asString() : "";
		const auto& callable = args.back();
		if (!callable.callableThreadSafe) {
			EventHub::instance().emit("systemwatch.error", {
				{"error", "systemwatch callbacks fire from the background polling thread and need a thread-safe callable (e.g. a Python function). Lua callables are not thread-safe; register the watch from Python instead."}
			}, "systemwatch");
			return ScriptValue::fromInt(0);
		}
		auto callback = callable.callableVal;  // copy; held by the closure
		const uint64_t id = SystemWatcher::defaultInstance().watchWindow(
			title, [callback](const std::string& action, uint64_t handle, const std::string& wtitle) {
				std::unordered_map<std::string, ScriptValue> payload = {
					{"action", ScriptValue::fromString(action)},
					{"handle", ScriptValue::fromInt(static_cast<int64_t>(handle))},
					{"title", ScriptValue::fromString(wtitle)},
				};
				EventHub::instance().emit(
					"systemwatch.window",
					{
						{"action", action},
						{"handle", handle},
						{"title", wtitle},
					},
					"systemwatch");
				try {
					callback({ScriptValue::fromObject(std::move(payload))});
				} catch (const std::exception& e) {
					spdlog::error("[systemwatch] script callback exception: {}", e.what());
				} catch (...) {
					spdlog::error("[systemwatch] script callback unknown exception");
				}
			});
		return ScriptValue::fromInt(static_cast<int64_t>(id));
	}, "title?:string, callback:function -> id:int"});

	// unwatch(id) -> boolean
	mod.functions.push_back({"unwatch", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 1 || !args[0].isInt()) {
			return ScriptValue::fromBool(false);
		}
		return ScriptValue::fromBool(
			SystemWatcher::defaultInstance().unwatch(static_cast<uint64_t>(args[0].asInt())));
	}, "id:int -> boolean"});

	// clearAll() -> nil
	mod.functions.push_back({"clearAll", [](const std::vector<ScriptValue>&) -> ScriptValue {
		SystemWatcher::defaultInstance().unwatchAll();
		return ScriptValue::null();
	}, "() -> nil"});

	// watchCount() -> int (total registrations; watchCount("process")/watchCount("window") per kind)
	mod.functions.push_back({"watchCount", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		const auto& watcher = SystemWatcher::defaultInstance();
		if (args.size() >= 1 && args[0].isString()) {
			const auto& kind = args[0].asString();
			if (kind == "process") {
				return ScriptValue::fromInt(static_cast<int64_t>(watcher.count(SystemWatchKind::Process)));
			}
			if (kind == "window") {
				return ScriptValue::fromInt(static_cast<int64_t>(watcher.count(SystemWatchKind::Window)));
			}
			return ScriptValue::fromInt(0);
		}
		return ScriptValue::fromInt(static_cast<int64_t>(watcher.count()));
	}, "kind?:string -> int"});

	return mod;
}

} // namespace modules
} // namespace script
} // namespace wingman
