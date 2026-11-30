// EventHub throughput benchmark: synchronous exact-type dispatch is the common
// path of the system event surface (bridge / trigger / macro state); this
// measures emit end-to-end cost and subscription churn.
// Process-level singleton: clear() isolates each section.

#include "bench.hpp"

#include <wingman/event.hpp>

#include <nlohmann/json.hpp>

#include <string>

using namespace wingman;
using wingman::bench::Bench;

int main() {
    auto& hub = EventHub::instance();
    Bench b("event_hub");

    b.header("emit to 1 subscriber (empty payload)");
    hub.subscribe("bench.one", [](const EventMessage&) {});
    b.run("emit empty payload, 1 subscriber", [&] {
        hub.emit("bench.one");
    }, 100000);

    b.header("emit to 10 subscribers (empty payload)");
    for (int i = 0; i < 9; ++i) {
        hub.subscribe("bench.ten", [](const EventMessage&) {});
    }
    b.run("emit empty payload, 10 subscribers", [&] {
        hub.emit("bench.ten");
    }, 100000);

    b.header("emit with 1KB payload");
    const std::string kb(1024, 'x');
    const nlohmann::json payload = {{"data", kb}, {"seq", 1}};
    hub.subscribe("bench.payload", [](const EventMessage&) {});
    b.run("emit 1KB payload, 1 subscriber", [&] {
        hub.emit("bench.payload", payload);
    }, 50000);

    b.header("subscription register/unregister churn");
    b.run("subscribe + unsubscribe cycle", [&] {
        const auto id = hub.subscribe("bench.churn", [](const EventMessage&) {});
        hub.unsubscribe(id);
    }, 20000);

    hub.clear();
    std::cout << "\ndone\n";
    return 0;
}
