#include "wingman/runtime/rpc/macro_handler.hpp"

namespace wingman::rpc {

void registerMacroHandlers(RpcDispatcher& dispatcher, MacroRecorder& recorder) {
	using json = nlohmann::json;

	dispatcher.registerHandler("macro.start", [&recorder](const json&) -> json {
		recorder.start();
		return {{"success", true}, {"recording", recorder.isRecording()}};
	});

	dispatcher.registerHandler("macro.stop", [&recorder](const json&) -> json {
		recorder.stop();
		return {
			{"success", true},
			{"recording", recorder.isRecording()},
			{"eventCount", recorder.getEventCount()},
		};
	});

	dispatcher.registerHandler("macro.play", [&recorder](const json& params) -> json {
		// Clamp at the RPC boundary: speed=0 reaching playback's integer division triggers SIGFPE
		// (crashing the process), while a negative speed makes (delay*100)/speed negative and underflows when assigned
		// to an unsigned long, producing a huge delay that hangs playback; non-positive repeat has no meaning.
		// The platform recorder implementations (X11/Win32/Cocoa) share this contract, enforced here at a single point.
		int speed = params.value("speed", 100);
		int repeat = params.value("repeat", 1);
		speed = speed < 1 ? 1 : speed;
		repeat = repeat < 1 ? 1 : repeat;
		// Playback runs synchronously on the calling thread (including sleeps between events); the GUI should invoke this asynchronously to avoid blocking.
		recorder.playback(speed, repeat);
		return {{"success", true}};
	});

	dispatcher.registerHandler("macro.status", [&recorder](const json&) -> json {
		return {
			{"recording", recorder.isRecording()},
			{"paused", recorder.isPaused()},
			{"eventCount", recorder.getEventCount()},
		};
	});

	dispatcher.registerHandler("macro.save", [&recorder](const json& params) -> json {
		const std::string path = params.value("path", "");
		if (path.empty()) {
			return {{"success", false}, {"error", "Missing path"}};
		}
		if (!recorder.saveToJSON(path)) {
			return {{"success", false}, {"error", "Failed to save macro"}};
		}
		return {{"success", true}, {"eventCount", recorder.getEventCount()}};
	});

	dispatcher.registerHandler("macro.load", [&recorder](const json& params) -> json {
		const std::string path = params.value("path", "");
		if (path.empty()) {
			return {{"success", false}, {"error", "Missing path"}};
		}
		if (!recorder.loadFromJSON(path)) {
			return {{"success", false}, {"error", "Failed to load macro"}};
		}
		return {{"success", true}, {"eventCount", recorder.getEventCount()}};
	});

	dispatcher.registerHandler("macro.clear", [&recorder](const json&) -> json {
		recorder.clear();
		return {{"success", true}};
	});
}

} // namespace wingman::rpc
