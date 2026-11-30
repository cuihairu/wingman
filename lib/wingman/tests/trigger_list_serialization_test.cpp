#include <gtest/gtest.h>
#include "wingman/rpc/rpc_dispatcher.hpp"
#include "wingman/rpc/trigger_handler.hpp"
#include "wingman/trigger.hpp"
#include "wingman/platform/mock_input.hpp"
#include <nlohmann/json.hpp>

using namespace wingman;
using namespace wingman::rpc;
using json = nlohmann::json;

// trigger_handler.cpp batch-9 coverage closure (2026-09-23): ListTriggers in rpc_test.cpp only
// listed the ColorFound + Click combination, leaving all other enum cases of
// triggerTypeToString/actionTypeToString uncovered. This file lists all condition/action enum types
// plus invalid enum fallbacks to cover every case and the post-switch fallback return of both serializers.

namespace {

class TriggerListSerializationTest : public ::testing::Test {
protected:
	void SetUp() override {
		registerTriggerHandlers(dispatcher, manager);
	}

	json call(const std::string& method, const json& params = json::object()) {
		json req = {{"method", method}, {"id", "1"}, {"params", params}};
		return json::parse(dispatcher.dispatch(req.dump()));
	}

	json addTrigger(const std::string& name, const json& condition, json actions) {
		json params = {{"config", {
			{"name", name},
			{"condition", condition},
			{"actions", std::move(actions)}
		}}};
		return call("trigger.add", params);
	}

	RpcDispatcher dispatcher;
	TriggerManager manager{std::make_shared<platform::mock::MockInput>()};
};

} // anonymous namespace

// String serialization of all 11 condition types (each triggerTypeToString case)
TEST_F(TriggerListSerializationTest, ListSerializesAllConditionTypes) {
	const std::vector<std::string> types = {
		"ColorFound", "ColorLost", "ImageFound", "ImageLost", "WindowOpened",
		"WindowClosed", "ProcessStarted", "ProcessStopped", "TimeElapsed",
		"HotkeyPressed", "PixelChanged"
	};
	for (size_t i = 0; i < types.size(); ++i) {
		auto resp = addTrigger("cond-" + types[i],
			{{"type", types[i]}, {"value", "#FF0000"}},
			json::array({{{"type", "Log"}}}));
		ASSERT_TRUE(resp["data"]["success"].get<bool>()) << types[i];
	}

	auto list = call("trigger.list");
	const auto& triggers = list["data"]["result"]["triggers"];
	ASSERT_EQ(triggers.size(), types.size());
	for (const auto& t : triggers) {
		EXPECT_EQ(t["type"].get<std::string>(), t["name"].get<std::string>().substr(5))
			<< t["name"].get<std::string>();
	}
}

// String serialization of all 10 action types (each actionTypeToString case)
TEST_F(TriggerListSerializationTest, ListSerializesAllActionTypes) {
	const std::vector<std::string> actions = {
		"RunScript", "Click", "KeyPress", "Type", "StopScript",
		"PauseScript", "ShowMessage", "PlayAudio", "Log", "Delay"
	};
	json actionArr = json::array();
	for (const auto& a : actions) {
		actionArr.push_back({{"type", a}, {"value", "v-" + a}, {"x", 1}, {"y", 2}, {"delay", 3}});
	}
	auto resp = addTrigger("all-actions", {{"type", "ColorFound"}}, std::move(actionArr));
	ASSERT_TRUE(resp["data"]["success"].get<bool>());

	auto list = call("trigger.list");
	const auto& triggers = list["data"]["result"]["triggers"];
	ASSERT_EQ(triggers.size(), 1u);
	const auto& gotActions = triggers[0]["actions"];
	ASSERT_EQ(gotActions.size(), actions.size());
	for (size_t i = 0; i < actions.size(); ++i) {
		EXPECT_EQ(gotActions[i]["type"].get<std::string>(), actions[i]);
		EXPECT_EQ(gotActions[i]["value"].get<std::string>(), "v-" + actions[i]);
	}
}

// Fallback when an invalid enum is stored: value 999 inserted via static_cast; with no switch match,
// each serializer hits its fallback return ("ColorFound" / "Log"), tolerating rather than crashing
TEST_F(TriggerListSerializationTest, ListFallsBackOnInvalidEnumValues) {
	json params = {{"config", {
		{"name", "bogus-enum"},
		{"condition", {{"type", 999}}},
		{"actions", json::array({{{"type", 999}}})}
	}}};
	auto resp = call("trigger.add", params);
	ASSERT_TRUE(resp["data"]["success"].get<bool>());

	auto list = call("trigger.list");
	const auto& triggers = list["data"]["result"]["triggers"];
	ASSERT_EQ(triggers.size(), 1u);
	EXPECT_EQ(triggers[0]["type"].get<std::string>(), "ColorFound");
	ASSERT_EQ(triggers[0]["actions"].size(), 1u);
	EXPECT_EQ(triggers[0]["actions"][0]["type"].get<std::string>(), "Log");
}
