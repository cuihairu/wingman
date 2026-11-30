#include "wingman/runtime/notify_bridge.hpp"

#include "wingman/agentcore/event_buffer.hpp"
#include "wingman/event.hpp"

namespace wingman::runtime {

void installNotifyBridge() {
	// EventHub locates by subscription name for dedup: skip if it already exists (installed twice by a script or a previous start)
	if (EventHub::instance().subscriptionByName("notify.tray_bridge").has_value()) {
		return;
	}

	static const char* kTypes[] = {
		"notify.tray.show", "notify.tray.hide", "notify.tray.badge", "notify.tray.tooltip",
	};
	for (const char* type : kTypes) {
		// Strip the "notify." prefix from intent-event methods (notify.tray.show -> tray.show)
		EventHub::instance().subscribe(type, [type](const EventMessage& msg) {
			const std::string method = std::string(type).substr(std::string("notify.").size());
			EventBuffer::instance().push(method, msg.payload);
		}, "notify.tray_bridge");
	}
}

} // namespace wingman::runtime
