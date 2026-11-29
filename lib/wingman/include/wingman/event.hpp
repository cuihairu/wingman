#pragma once

#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include <nlohmann/json.hpp>
#include <cstdint>

namespace wingman {

// Event system limits to prevent resource exhaustion
constexpr size_t MAX_EVENT_TYPE_LENGTH = 256;
constexpr size_t MAX_EVENT_NAME_LENGTH = 128;
constexpr size_t MAX_SUBSCRIPTIONS_PER_EVENT = 1000;

struct EventMessage {
    std::string type;
    std::string source;
    std::string correlationId;
    uint64_t timestamp = 0;
    int priority = 0;
    nlohmann::json payload = nlohmann::json::object();
};

using EventHandler = std::function<void(const EventMessage&)>;

// Subscription snapshot: the listener description returned by query
// interfaces (no handler body).
struct SubscriptionInfo {
    uint64_t id = 0;
    std::string type; // Event type name
    std::string name; // Listener name (empty string for anonymous subscriptions)
    bool once = false;
};

class EventHub {
public:
    static EventHub& instance();

    uint64_t subscribe(const std::string& type,
                       EventHandler handler,
                       const std::string& name = "",
                       bool once = false);

    void unsubscribe(uint64_t subscriptionId);
    void unsubscribe(const std::string& name);

    // Listener lookup: return the subscription snapshot by subscription ID;
    // empty when not found.
    std::optional<SubscriptionInfo> subscription(uint64_t subscriptionId);
    // Lookup by listener name (multiple subscriptions may share a name;
    // returns the earliest registered; anonymous subscriptions cannot be
    // looked up by name).
    std::optional<SubscriptionInfo> subscriptionByName(const std::string& name);
    // All subscription snapshots for one event type, sorted by subscription
    // ID ascending (registration order).
    std::vector<SubscriptionInfo> subscriptionsForType(const std::string& type);

    void emit(const std::string& type,
              const nlohmann::json& payload = nlohmann::json::object(),
              const std::string& source = "",
              const std::string& correlationId = "",
              int priority = 0);

    void clear();
    // Clear only all subscriptions for the specified event (no-op when the
    // event does not exist).
    void clear(const std::string& type);

private:
    struct Subscription {
        EventHandler handler;
        std::string name;
        bool once = false;
    };

    EventHub() = default;

    uint64_t nextSubscriptionId_ = 1;
    std::mutex mutex_;
    std::unordered_map<std::string, std::unordered_map<uint64_t, Subscription>> subscriptions_;
    std::unordered_map<uint64_t, std::string> subscriptionTypes_;
};

} // namespace wingman
