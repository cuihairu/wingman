#include "wingman/runtime/rpc/event_handler.hpp"
#include "wingman/agentcore/event_buffer.hpp"

namespace wingman::rpc {

void registerEventHandlers(RpcDispatcher& dispatcher) {
	using json = nlohmann::json;

	dispatcher.registerHandler("events.drain", [](const json& params) -> json {
		// Cap per fetch so a GUI that has been offline for a long time does not transfer too many events at once.
		const std::size_t max = params.value("max", 500u);
		auto events = wingman::runtime::EventBuffer::instance().drain(max);

		json arr = json::array();
		for (const auto& evt : events) {
			arr.push_back(evt.toJson());
		}

		return {
			{"events", std::move(arr)},
			{"remaining", wingman::runtime::EventBuffer::instance().size()},
			{"dropped", wingman::runtime::EventBuffer::instance().dropped()},
		};
	});
}

} // namespace wingman::rpc
