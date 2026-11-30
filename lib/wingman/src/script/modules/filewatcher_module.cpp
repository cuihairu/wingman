#include "filewatcher_module.hpp"
#include "wingman/filewatcher.hpp"
#include "wingman/platform/ifilewatcher.hpp"
#include "wingman/event.hpp"
#include <spdlog/spdlog.h>

#include <mutex>
#include <unordered_map>

namespace wingman {
namespace script {
namespace modules {

namespace {

// Module-level bookkeeping: the native IFileWatcher only offers unwatch-by-id plus counting, so
// the script-facing isWatching/getWatchedPaths path-query semantics are backed by this table;
// re-registering the same path unwatches the old watch first, then attaches the new one
// (no native count leak).
struct WatchEntry {
	uint64_t id = 0;
	bool recursive = true;
};
std::mutex g_watchMutex;
std::unordered_map<std::string, WatchEntry> g_watches;

std::string changeTypeName(platform::FileChangeType type) {
	switch (type) {
	case platform::FileChangeType::Added: return "added";
	case platform::FileChangeType::Removed: return "removed";
	case platform::FileChangeType::Modified: return "modified";
	case platform::FileChangeType::RenamedOld: return "renamed_old";
	case platform::FileChangeType::RenamedNew: return "renamed_new";
	}
	return "modified";
}

} // namespace

// filewatcher module (script bridge wired to the real implementation): connects directly to the
// native FileWatcher (inotify/FSEvents/Win32 platform backends). Callbacks are triggered on the
// platform backend thread, so calling a non-thread-safe callable (e.g. Lua) across threads would
// crash; gate on callableThreadSafe (same as hotkey/systemwatch). Matching changes also go to
// EventHub as "filewatcher.changed" (source "filewatcher", subject to the same thread-safety rule).
ModuleDescriptor createFileWatcherModule() {
	ModuleDescriptor mod;
	mod.name = "filewatcher";

	// watch(path, callback, recursive?) -> id (0 = failure; re-registering the same path replaces the old watch)
	mod.functions.push_back({"watch", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 2 || !args[0].isString() || !args[1].isCallable()) {
			return ScriptValue::fromInt(0);
		}
		if (!args[1].callableThreadSafe) {
			EventHub::instance().emit("filewatcher.error", {
				{"error", "The file-watch callback fires on a platform backend thread and requires a thread-safe callable (e.g. a Python function). Lua callables are not thread-safe; register the listener from Python instead."}
			}, "filewatcher");
			return ScriptValue::fromInt(0);
		}
		const std::string path = args[0].asString();
		const bool recursive = args.size() < 3 || !args[2].isBool() || args[2].asBool();
		auto callback = args[1].callableVal;  // copy; owned by the closure
		const uint64_t id = FileWatcher::watch(path,
			[callback](const platform::FileChange& change) {
				const std::string type = changeTypeName(change.type);
				std::unordered_map<std::string, ScriptValue> payload = {
					{"type", ScriptValue::fromString(type)},
					{"path", ScriptValue::fromString(change.path)},
					{"oldPath", ScriptValue::fromString(change.oldPath)},
					{"timestamp", ScriptValue::fromInt(static_cast<int64_t>(change.timestamp))},
				};
				EventHub::instance().emit(
					"filewatcher.changed",
					{
						{"type", type},
						{"path", change.path},
						{"oldPath", change.oldPath},
						{"timestamp", change.timestamp},
					},
					"filewatcher");
				try {
					callback({ScriptValue::fromObject(std::move(payload))});
				} catch (const std::exception& e) {
					spdlog::error("[filewatcher] script callback exception: {}", e.what());
				} catch (...) {
					spdlog::error("[filewatcher] script callback unknown exception");
				}
			}, recursive);
		if (id == 0) {
			return ScriptValue::fromInt(0);
		}
		{
			std::lock_guard<std::mutex> lock(g_watchMutex);
			auto it = g_watches.find(path);
			if (it != g_watches.end()) {
				const uint64_t oldId = it->second.id;
				if (oldId != id) {
					FileWatcher::unwatch(oldId); // replace the registration without leaking the old count
				}
			}
			g_watches[path] = WatchEntry{id, recursive};
		}
		return ScriptValue::fromInt(static_cast<int64_t>(id));
	}, "path:string, callback:function, recursive?:boolean -> id:int"});

	// unwatch(path) -> boolean (unwatches all watches for that path)
	mod.functions.push_back({"unwatch", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 1 || !args[0].isString()) {
			return ScriptValue::fromBool(false);
		}
		const std::string path = args[0].asString();
		{
			std::lock_guard<std::mutex> lock(g_watchMutex);
			g_watches.erase(path);
		}
		return ScriptValue::fromBool(FileWatcher::unwatchPath(path) > 0);
	}, "path:string -> boolean"});

	// unwatchAll() -> nil
	mod.functions.push_back({"unwatchAll", [](const std::vector<ScriptValue>&) -> ScriptValue {
		std::lock_guard<std::mutex> lock(g_watchMutex);
		for (const auto& [path, entry] : g_watches) {
			FileWatcher::unwatch(entry.id);
		}
		g_watches.clear();
		return ScriptValue::null();
	}, "() -> nil"});

	// isWatching(path) -> boolean
	mod.functions.push_back({"isWatching", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 1 || !args[0].isString()) {
			return ScriptValue::fromBool(false);
		}
		std::lock_guard<std::mutex> lock(g_watchMutex);
		return ScriptValue::fromBool(g_watches.count(args[0].asString()) > 0);
	}, "path:string -> boolean"});

	// getWatchedPaths() -> string[]
	mod.functions.push_back({"getWatchedPaths", [](const std::vector<ScriptValue>&) -> ScriptValue {
		std::vector<ScriptValue> arr;
		{
			std::lock_guard<std::mutex> lock(g_watchMutex);
			arr.reserve(g_watches.size());
			for (const auto& [path, entry] : g_watches) {
				arr.push_back(ScriptValue::fromString(path));
			}
		}
		return ScriptValue::fromArray(std::move(arr));
	}, "() -> string[]"});

	return mod;
}

} // namespace modules
} // namespace script
} // namespace wingman
