#include "wingman/runtime/notify_bridge.hpp"

#include "wingman/agentcore/event_buffer.hpp"
#include "wingman/event.hpp"

namespace wingman::runtime {

// Unified system event source → local IPC event stream bridge (GUI/Dashboard visibility).
//
// Background change events from systemwatch / filewatcher / trigger / macro / hotkey
// and script-layer lifecycle events from task / orchestration are each emitted
// synchronously to EventHub (see "built-in event sources" in docs/api/event.md);
// this bridge forwards those events as-is to EventBuffer, which the GUI pulls via
// RPC `events.drain`. Methods map one-to-one with EventHub event names -- no renaming.
//
// Difference from installNotifyBridge: the tray bridge strips the notify.* prefix
// (rewriting semantics), while this bridge leaves events unchanged (event name is
// the method). The two use different subscription names and do not interfere.
//
// Note: these events are triggered by module background threads (polling / platform
// backends / hooks / scheduler threads), and subscription callbacks run synchronously
// on emit. This bridge's callback only does one EventBuffer::push (thread-safe) with
// no script interaction, so the callableThreadSafe constraint does not apply.
void installSystemEventBridge() {
	// EventHub deduplicates by subscription name: skip if already installed
	// (by a script or a repeated start).
	if (EventHub::instance().subscriptionByName("system_event_bridge").has_value()) {
		return;
	}

	static const char* kTypes[] = {
		"systemwatch.process",
		"systemwatch.window",
		"systemwatch.error",
		"filewatcher.changed",
		"filewatcher.error",
		"trigger.fired",
		"trigger.action",
		"macro.state",
		"macro.recorded",
		"hotkey.error",
		// Task/workflow lifecycle (emitted by worker/scheduler threads;
		// task.* event surface and orchestration.* flow-level events make task
		// progress and final outcomes visible in the GUI)
		"task.submitted",
		"task.started",
		"task.succeeded",
		"task.failed",
		"task.timeout",
		"task.canceled",
		"task.paused",
		"task.resumed",
		"task.error",
		"orchestration.started",
		"orchestration.task_finished",
		"orchestration.finished",
		"orchestration.error",
	};
	for (const char* type : kTypes) {
		// Event name is the method; forward as-is.
		EventHub::instance().subscribe(type, [type](const EventMessage& msg) {
			EventBuffer::instance().push(type, msg.payload);
		}, "system_event_bridge");
	}
}

} // namespace wingman::runtime
