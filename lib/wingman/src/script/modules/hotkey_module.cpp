#include "wingman/script/iscript_engine.hpp"
#include "wingman/hotkey.hpp"
#include "wingman/event.hpp"
#include <spdlog/spdlog.h>

namespace wingman {
namespace script {
namespace modules {

// hotkey module (todo 2026-10-04 P1-5: global hotkey listening).
// Polling-based global key-state monitoring goes through HotkeyManager
// (wingman/hotkey.hpp). Callbacks fire from the manager's background thread;
// calling non-thread-safe callables (e.g. Lua) across threads would crash,
// so they are gated by callableThreadSafe (mirroring misc_modules
// on_property_changed).
ModuleDescriptor createHotkeyModule() {
	ModuleDescriptor mod;
	mod.name = "hotkey";

	// register(combo, callback) -> id (0 = failure)
	mod.functions.push_back({"register", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 2 || !args[0].isString() || !args[1].isCallable()) {
			return ScriptValue::fromInt(0);
		}
		// Callbacks fire from the background polling thread; reject non-thread-safe callables (e.g. Lua)
		if (!args[1].callableThreadSafe) {
			EventHub::instance().emit("hotkey.error", {
				{"error", "Hotkey callbacks fire from a background thread and require a thread-safe callable (e.g. a Python function). Lua callables are not thread-safe; use Python to register hotkeys."}
			}, "hotkey");
			return ScriptValue::fromInt(0);
		}
		auto callback = args[1].callableVal;  // copy; held by the closure
		const uint64_t id = HotkeyManager::defaultInstance().registerHotkey(
			args[0].asString(), [callback]() {
				try {
					callback({});
				} catch (const std::exception& e) {
					spdlog::error("[hotkey] script callback exception: {}", e.what());
				} catch (...) {
					spdlog::error("[hotkey] script callback unknown exception");
				}
			});
		return ScriptValue::fromInt(static_cast<int64_t>(id));
	}, "combo:string, callback:function -> id:int"});

	// unregister(id) -> boolean
	mod.functions.push_back({"unregister", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.size() < 1 || !args[0].isInt()) {
			return ScriptValue::fromBool(false);
		}
		return ScriptValue::fromBool(
			HotkeyManager::defaultInstance().unregister(static_cast<uint64_t>(args[0].asInt())));
	}, "id:int -> boolean"});

	return mod;
}

} // namespace modules
} // namespace script
} // namespace wingman
