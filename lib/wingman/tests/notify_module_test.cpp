#include <gtest/gtest.h>

#include "wingman/script/iscript_engine.hpp"
#include "wingman/event.hpp"

#include <atomic>
#include <nlohmann/json.hpp>

namespace wingman {
namespace script {
namespace modules {

ModuleDescriptor createNotifyModule();

} // namespace modules
} // namespace script
} // namespace wingman

using namespace wingman::script;
using namespace wingman::script::modules;

namespace {

ModuleDescriptor::FunctionEntry findNotifyFunction(const ModuleDescriptor& mod, const std::string& name) {
	for (const auto& fn : mod.functions) {
		if (fn.name == name) return fn;
	}
	return {};
}

} // namespace

TEST(NotifyModuleTest, HasExpectedFunctions) {
	auto mod = createNotifyModule();
	EXPECT_EQ(mod.name, "notify");
	ASSERT_GE(mod.functions.size(), 11u);

	bool hasDebug = false, hasInfo = false, hasWarn = false, hasError = false;
	bool hasToast = false, hasWebhook = false, hasBridge = false;
	bool hasTrayShow = false, hasTrayHide = false, hasTrayBadge = false, hasTrayTooltip = false;
	for (const auto& fn : mod.functions) {
		if (fn.name == "debug") hasDebug = true;
		if (fn.name == "info") hasInfo = true;
		if (fn.name == "warn") hasWarn = true;
		if (fn.name == "error") hasError = true;
		if (fn.name == "toast") hasToast = true;
		if (fn.name == "webhook") hasWebhook = true;
		if (fn.name == "bridge") hasBridge = true;
		if (fn.name == "trayShow") hasTrayShow = true;
		if (fn.name == "trayHide") hasTrayHide = true;
		if (fn.name == "traySetBadge") hasTrayBadge = true;
		if (fn.name == "traySetTooltip") hasTrayTooltip = true;
	}
	EXPECT_TRUE(hasDebug);
	EXPECT_TRUE(hasInfo);
	EXPECT_TRUE(hasWarn);
	EXPECT_TRUE(hasError);
	EXPECT_TRUE(hasToast);
	EXPECT_TRUE(hasWebhook);
	EXPECT_TRUE(hasBridge);
	EXPECT_TRUE(hasTrayShow);
	EXPECT_TRUE(hasTrayHide);
	EXPECT_TRUE(hasTrayBadge);
	EXPECT_TRUE(hasTrayTooltip);
}

TEST(NotifyModuleTest, DebugReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "debug");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({ScriptValue::fromString("test debug message")});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, DebugWithMeta) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "debug");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("debug with meta"),
		ScriptValue::fromObject({{"key", ScriptValue::fromString("value")}})
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, DebugEmptyArgsReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "debug");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, DebugNonStringArgReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "debug");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({ScriptValue::fromInt(42)});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, InfoReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "info");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({ScriptValue::fromString("test info message")});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, InfoWithMeta) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "info");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("info with meta"),
		ScriptValue::fromObject({{"count", ScriptValue::fromInt(10)}})
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, InfoEmptyArgsReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "info");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, WarnReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "warn");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({ScriptValue::fromString("test warn message")});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, WarnWithMeta) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "warn");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("warn with meta"),
		ScriptValue::fromObject({{"level", ScriptValue::fromInt(2)}})
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, WarnEmptyArgsReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "warn");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, ErrorReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "error");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({ScriptValue::fromString("test error message")});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, ErrorWithMeta) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "error");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("error with meta"),
		ScriptValue::fromObject({{"code", ScriptValue::fromInt(500)}})
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, ErrorEmptyArgsReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "error");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, ToastReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "toast");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("Title"),
		ScriptValue::fromString("Toast message")
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, ToastWithLevel) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "toast");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("Title"),
		ScriptValue::fromString("Toast message"),
		ScriptValue::fromString("warning")
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, ToastEmptyArgsReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "toast");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, ToastInsufficientArgsReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "toast");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({ScriptValue::fromString("only one arg")});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, WebhookReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "webhook");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({ScriptValue::fromString("https://example.com/hook")});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, WebhookWithPayload) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "webhook");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("https://example.com/hook"),
		ScriptValue::fromObject({{"data", ScriptValue::fromString("test")}})
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, WebhookEmptyArgsReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "webhook");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, BridgeReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "bridge");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("source.event"),
		ScriptValue::fromString("event://target.event")
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, BridgeWithHttpTarget) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "bridge");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("source.event"),
		ScriptValue::fromString("https://example.com/webhook"),
		ScriptValue::fromObject({{"transform", ScriptValue::fromObject({{"key", ScriptValue::fromString("val")}})}})
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, BridgeEmptyArgsReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "bridge");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, BridgeInsufficientArgsReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "bridge");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({ScriptValue::fromString("only one")});
	EXPECT_TRUE(result.isNull());
}

// ========== toJson Coverage Tests ==========

TEST(NotifyModuleTest, DebugWithArrayMeta) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "debug");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("debug with array"),
		ScriptValue::fromObject({{"items", ScriptValue::fromArray({
			ScriptValue::fromInt(1),
			ScriptValue::fromString("two"),
			ScriptValue::fromBool(true)
		})}})
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, DebugWithFloatMeta) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "debug");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("debug with float"),
		ScriptValue::fromObject({{"pi", ScriptValue::fromFloat(3.14)}})
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, DebugWithBoolMeta) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "debug");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("debug with bool"),
		ScriptValue::fromObject({{"active", ScriptValue::fromBool(true)}})
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, DebugWithNullMeta) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "debug");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("debug with null"),
		ScriptValue::fromObject({{"data", ScriptValue::null()}})
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, DebugWithNestedArrayMeta) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "debug");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("nested"),
		ScriptValue::fromObject({{"matrix", ScriptValue::fromArray({
			ScriptValue::fromArray({ScriptValue::fromInt(1), ScriptValue::fromInt(2)}),
			ScriptValue::fromArray({ScriptValue::fromInt(3), ScriptValue::fromInt(4)})
		})}})
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, InfoWithNullMeta) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "info");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("info with null"),
		ScriptValue::fromObject({{"nothing", ScriptValue::null()}})
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, WarnWithArrayMeta) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "warn");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("warn with array"),
		ScriptValue::fromObject({{"errors", ScriptValue::fromArray({
			ScriptValue::fromString("err1"),
			ScriptValue::fromString("err2")
		})}})
	});
	EXPECT_TRUE(result.isNull());
}

TEST(NotifyModuleTest, ErrorWithBoolMeta) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "error");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("error with bool"),
		ScriptValue::fromObject({{"fatal", ScriptValue::fromBool(false)}})
	});
	EXPECT_TRUE(result.isNull());
}

// ========== Bridge with event:// target ==========

TEST(NotifyModuleTest, BridgeWithEventTarget) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "bridge");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("source.event"),
		ScriptValue::fromString("event://target.event"),
		ScriptValue::fromObject({{"transform", ScriptValue::fromObject({{"key", ScriptValue::fromString("val")}})}})
	});
	EXPECT_TRUE(result.isNull());
}

// ========== Webhook with options ==========

TEST(NotifyModuleTest, WebhookWithOptions) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "webhook");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("https://example.com/hook"),
		ScriptValue::fromObject({{"data", ScriptValue::fromString("test")}}),
		ScriptValue::fromObject({{"timeout", ScriptValue::fromInt(5000)}})
	});
	EXPECT_TRUE(result.isNull());
}

// ========== Debug with Object Meta containing all types ==========

TEST(NotifyModuleTest, DebugWithObjectMetaAllTypes) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "debug");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("debug with object"),
		ScriptValue::fromObject({
			{"nested", ScriptValue::fromObject({{"a", ScriptValue::fromInt(1)}})},
			{"flag", ScriptValue::fromBool(true)},
			{"ratio", ScriptValue::fromFloat(2.5)},
			{"nothing", ScriptValue::null()},
			{"items", ScriptValue::fromArray({ScriptValue::fromString("x")})}
		})
	});
	EXPECT_TRUE(result.isNull());
}

// ========== Toast with non-string level ==========

TEST(NotifyModuleTest, ToastWithNonStringLevelUsesDefault) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "toast");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("Title"),
		ScriptValue::fromString("Message"),
		ScriptValue::fromInt(42)  // non-string level, should use default "info"
	});
	EXPECT_TRUE(result.isNull());
}

// ========== Warn with null meta ==========

TEST(NotifyModuleTest, WarnWithNullMeta) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "warn");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({
		ScriptValue::fromString("warn msg"),
		ScriptValue::null()
	});
	EXPECT_TRUE(result.isNull());
}

// ========== Error with non-string arg ==========

TEST(NotifyModuleTest, ErrorWithNonStringArgReturnsNull) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "error");
	ASSERT_FALSE(fn.name.empty());

	auto result = fn({ScriptValue::fromInt(500)});
	EXPECT_TRUE(result.isNull());
}

// ========== bridge lambda actually driven (2026-09-22 sixth coverage batch) ==========
// Previously the bridge cases only asserted that registration returned null;
// the subscribed callback was never triggered by an emit. Here an EventHub
// source event really executes the http:// branch and the event:// forwarding branch.

TEST(NotifyModuleTest, BridgeForwardsToEventTargetOnEmit) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "bridge");
	ASSERT_FALSE(fn.name.empty());

	static std::atomic<int> seq{0};
	const int id = seq++;
	const std::string src = "bridge6.src." + std::to_string(id);
	const std::string dst = "bridge6.dst." + std::to_string(id);

	nlohmann::json received = nlohmann::json::object();
	auto subId = wingman::EventHub::instance().subscribe(dst,
		[&received](const wingman::EventMessage& msg) { received = msg.payload; });

	auto result = fn({
		ScriptValue::fromString(src),
		ScriptValue::fromString("event://" + dst),
		ScriptValue::fromObject({{"transform", ScriptValue::fromObject(
			{{"marker", ScriptValue::fromString("bridge6")}})}})
	});
	EXPECT_TRUE(result.isNull());

	nlohmann::json payload = {{"k", "v"}};
	wingman::EventHub::instance().emit(src, payload, "test");

	EXPECT_EQ(received.value("marker", ""), "bridge6");
	ASSERT_TRUE(received.contains("original"));
	EXPECT_EQ(received["original"].value("k", ""), "v");

	wingman::EventHub::instance().unsubscribe(subId);
}

TEST(NotifyModuleTest, BridgeSameTargetReplacesOldSubscription) {
	// Tenth-batch subscription leak fix regression: building a bridge twice to
	// the same target first removes the old subscription. EventHub does not
	// deduplicate same-name subscriptions, so under the old implementation each
	// script rerun added another subscription -> the same event was forwarded N
	// times (same pattern as the ninth-batch db handle leak: the glue layer only
	// grew and never shrank).
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "bridge");
	ASSERT_FALSE(fn.name.empty());

	static std::atomic<int> seq3{0};
	const int id = seq3++;
	const std::string src = "bridge10.src." + std::to_string(id);
	const std::string dst = "bridge10.dst." + std::to_string(id);

	std::atomic<int> hits{0};
	auto subId = wingman::EventHub::instance().subscribe(dst,
		[&hits](const wingman::EventMessage&) { ++hits; });

	// build two bridges to the same (src -> event://dst): the second should remove the first subscription
	for (int i = 0; i < 2; ++i) {
		auto result = fn({
			ScriptValue::fromString(src),
			ScriptValue::fromString("event://" + dst),
			ScriptValue::fromObject({{"transform", ScriptValue::fromObject(
				{{"marker", ScriptValue::fromString("bridge10")}})}})
		});
		EXPECT_TRUE(result.isNull());
	}

	wingman::EventHub::instance().emit(src, {{"k", "v"}}, "test");
	// before the fix this was 2 (two subscriptions each delivering once); after the fix, exactly 1
	EXPECT_EQ(hits.load(), 1);

	wingman::EventHub::instance().unsubscribe(subId);
}

TEST(NotifyModuleTest, BridgeHttpTargetRoutesThroughWebhookSenderOnEmit) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "bridge");
	ASSERT_FALSE(fn.name.empty());

	static std::atomic<int> seq2{0};
	const std::string src = "bridge6.http." + std::to_string(seq2++);

	// capture the notify.webhook.blocked event emitted after a webhook rejection
	// (empty default whitelist -> send rejection path; note that bridge calls
	// g_webhookSender.send directly with an empty callback, bypassing
	// NotifyManager's notify.failed forwarding -- the blocked event is the only
	// outward signal of the rejection path)
	nlohmann::json blocked;
	auto subId = wingman::EventHub::instance().subscribe("notify.webhook.blocked",
		[&blocked](const wingman::EventMessage& msg) { blocked = msg.payload; });

	auto result = fn({
		ScriptValue::fromString(src),
		ScriptValue::fromString("https://127.0.0.1:9/hook"),
		ScriptValue::fromObject({{"transform", ScriptValue::fromObject(
			{{"key", ScriptValue::fromString("val")}})}})
	});
	EXPECT_TRUE(result.isNull());

	wingman::EventHub::instance().emit(src, {{"n", 1}}, "test");

	// synchronous rejection path: send checks the whitelist under the lock and emits blocked immediately
	EXPECT_EQ(blocked.value("url", ""), "https://127.0.0.1:9/hook");
	EXPECT_EQ(blocked.value("reason", ""), "URL not in whitelist or webhooks disabled");

	wingman::EventHub::instance().unsubscribe(subId);
}

// ========== tray intents (todo 2026-10-04 P1-6) ==========
// tray.* does not reach the system tray directly: it only emits notify.tray.*
// intent events to EventHub, which the runtime notify_bridge forwards to
// EventBuffer and the GUI lands in TrayIcon. This verifies intent emission and
// argument gating.

TEST(NotifyModuleTest, TrayShowEmitsIntentEvent) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "trayShow");
	ASSERT_FALSE(fn.name.empty());

	nlohmann::json received = nlohmann::json::object();
	auto subId = wingman::EventHub::instance().subscribe("notify.tray.show",
		[&received](const wingman::EventMessage& msg) {
			received = msg.payload;
		});

	auto result = fn({});
	EXPECT_TRUE(result.isBool());
	EXPECT_TRUE(result.asBool());

	EXPECT_TRUE(received.contains("timestamp"));
	EXPECT_TRUE(received["timestamp"].is_number());

	wingman::EventHub::instance().unsubscribe(subId);
}

TEST(NotifyModuleTest, TrayHideEmitsIntentEvent) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "trayHide");
	ASSERT_FALSE(fn.name.empty());

	nlohmann::json received = nlohmann::json::object();
	auto subId = wingman::EventHub::instance().subscribe("notify.tray.hide",
		[&received](const wingman::EventMessage& msg) { received = msg.payload; });

	auto result = fn({});
	EXPECT_TRUE(result.isBool());
	EXPECT_TRUE(result.asBool());

	EXPECT_TRUE(received["timestamp"].is_number());

	wingman::EventHub::instance().unsubscribe(subId);
}

TEST(NotifyModuleTest, TraySetBadgeTextAndClear) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "traySetBadge");
	ASSERT_FALSE(fn.name.empty());

	nlohmann::json received = nlohmann::json::object();
	std::atomic<int> hits{0};
	auto subId = wingman::EventHub::instance().subscribe("notify.tray.badge",
		[&received, &hits](const wingman::EventMessage& msg) {
			received = msg.payload;
			++hits;
		});

	// text badge
	auto result = fn({ScriptValue::fromString("3")});
	EXPECT_TRUE(result.isBool());
	EXPECT_TRUE(result.asBool());
	EXPECT_EQ(received.value("text", ""), "3");
	EXPECT_TRUE(received["timestamp"].is_number());

	// no args = clear the badge (text null), event still emitted (GUI side calls set_badge_label(None))
	result = fn({});
	EXPECT_TRUE(result.asBool());
	EXPECT_EQ(hits.load(), 2);
	ASSERT_TRUE(received.contains("text"));
	EXPECT_TRUE(received["text"].is_null());

	// invalid argument rejected: no emission, returns false
	result = fn({ScriptValue::fromInt(3)});
	EXPECT_TRUE(result.isBool());
	EXPECT_FALSE(result.asBool());
	EXPECT_EQ(hits.load(), 2);

	wingman::EventHub::instance().unsubscribe(subId);
}

TEST(NotifyModuleTest, TraySetTooltipTextAndClear) {
	auto mod = createNotifyModule();
	auto fn = findNotifyFunction(mod, "traySetTooltip");
	ASSERT_FALSE(fn.name.empty());

	nlohmann::json received = nlohmann::json::object();
	std::atomic<int> hits{0};
	auto subId = wingman::EventHub::instance().subscribe("notify.tray.tooltip",
		[&received, &hits](const wingman::EventMessage& msg) {
			received = msg.payload;
			++hits;
		});

	auto result = fn({ScriptValue::fromString("Running: backup")});
	EXPECT_TRUE(result.isBool());
	EXPECT_TRUE(result.asBool());
	EXPECT_EQ(received.value("text", ""), "Running: backup");

	// invalid argument rejected
	result = fn({ScriptValue::fromBool(true)});
	EXPECT_TRUE(result.isBool());
	EXPECT_FALSE(result.asBool());
	EXPECT_EQ(hits.load(), 1);

	// clear with no args
	result = fn({});
	EXPECT_TRUE(result.asBool());
	EXPECT_EQ(hits.load(), 2);
	ASSERT_TRUE(received.contains("text"));
	EXPECT_TRUE(received["text"].is_null());

	wingman::EventHub::instance().unsubscribe(subId);
}
