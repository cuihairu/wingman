#include <gtest/gtest.h>

#include "wingman/script/module_registry.hpp"
#include "wingman/system.hpp"
#include "wingman/human.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>

#ifndef _WIN32
#include <sys/stat.h>
#endif

using namespace wingman;
using namespace wingman::script;
using namespace wingman::script::modules;

// Batch-9 coverage closure (2026-09-23): timer_module_test.cpp covered the old after/every/
// cancel entry points; this file covers the setTimeout/setInterval/clearTimeout/clearInterval
// equivalents and the cancel success path; system glue adds getCpuUsage/getDiskInfo with args and
// getDisplayInfo's xrandr parsing chain (PATH-injected fake xrandr, real popen chain);
// human glue adds the generic setConfig entry's move_speed/typing_variance branches
// (existing tests only use the dedicated setMoveSpeed/setTypingVariance functions).

namespace {

ModuleDescriptor getModule(const std::string& name) {
	for (auto& mod : getAllModules()) {
		if (mod.name == name) return mod;
	}
	return {};
}

ScriptValue call(const ModuleDescriptor& mod, const std::string& fn, std::vector<ScriptValue> args = {}) {
	for (const auto& f : mod.functions) {
		if (f.name == fn) return f.func(args);
	}
	return ScriptValue::null();
}

ScriptValue nullCallback() {
	return ScriptValue::fromCallable([](const std::vector<ScriptValue>&) {
		return ScriptValue::null();
	});
}

bool waitFor(const std::function<bool()>& cond, int timeoutMs) {
	auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
	while (std::chrono::steady_clock::now() < deadline) {
		if (cond()) return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	return cond();
}

} // anonymous namespace

// ========== timer glue coverage ==========

TEST(TimerGlueRoundtripTest, SetTimeoutFiresCallbackOnce) {
	auto mod = getModule("timer");
	ASSERT_FALSE(mod.name.empty());

	std::atomic<bool> fired{false};
	auto id = call(mod, "setTimeout", {ScriptValue::fromInt(20),
		ScriptValue::fromCallable([&fired](const std::vector<ScriptValue>&) {
			fired = true;
			return ScriptValue::null();
		})});
	EXPECT_GT(id.asInt(), 0);
	EXPECT_TRUE(waitFor([&] { return fired.load(); }, 2000));
	EXPECT_TRUE(waitFor([&] { return call(mod, "count", {}).asInt() == 0; }, 2000));
}

TEST(TimerGlueRoundtripTest, SetTimeoutRejectsBadArgs) {
	auto mod = getModule("timer");
	ASSERT_FALSE(mod.name.empty());

	EXPECT_EQ(call(mod, "setTimeout", {}).asInt(), 0);                          // Missing args
	EXPECT_EQ(call(mod, "setTimeout", {ScriptValue::fromInt(10)}).asInt(), 0);  // Missing callback
	EXPECT_EQ(call(mod, "setTimeout", {ScriptValue::fromInt(10),
		ScriptValue::fromString("not-callable")}).asInt(), 0);
	EXPECT_EQ(call(mod, "setInterval", {ScriptValue::fromString("x"),
		ScriptValue::fromString("y")}).asInt(), 0);
}

TEST(TimerGlueRoundtripTest, SetIntervalFiresRepeatedlyUntilCancel) {
	auto mod = getModule("timer");
	ASSERT_FALSE(mod.name.empty());

	std::atomic<int> fired{0};
	auto id = call(mod, "setInterval", {ScriptValue::fromInt(30),
		ScriptValue::fromCallable([&fired](const std::vector<ScriptValue>&) {
			fired.fetch_add(1);
			return ScriptValue::null();
		})});
	ASSERT_GT(id.asInt(), 0);

	EXPECT_TRUE(waitFor([&] { return fired.load() >= 2; }, 2000));

	// Cancel success path: canceling a periodic timer returns true and it stops growing
	EXPECT_TRUE(call(mod, "cancel", {id}).asBool());
	std::this_thread::sleep_for(std::chrono::milliseconds(120));
	int stopped = fired.load();
	std::this_thread::sleep_for(std::chrono::milliseconds(120));
	EXPECT_EQ(fired.load(), stopped);
	EXPECT_FALSE(call(mod, "exists", {id}).asBool());
}

TEST(TimerGlueRoundtripTest, ClearAliasesStopTimers) {
	auto mod = getModule("timer");
	ASSERT_FALSE(mod.name.empty());

	auto timeoutId = call(mod, "setTimeout", {ScriptValue::fromInt(5000), nullCallback()});
	auto intervalId = call(mod, "setInterval", {ScriptValue::fromInt(5000), nullCallback()});
	ASSERT_GT(timeoutId.asInt(), 0);
	ASSERT_GT(intervalId.asInt(), 0);

	EXPECT_TRUE(call(mod, "clearTimeout", {timeoutId}).asBool());
	EXPECT_TRUE(call(mod, "clearInterval", {intervalId}).asBool());
	// Alias functions return false for missing args / unknown id
	EXPECT_FALSE(call(mod, "clearTimeout", {}).asBool());
	EXPECT_FALSE(call(mod, "clearInterval", {}).asBool());
	EXPECT_FALSE(call(mod, "cancel", {}).asBool());
	EXPECT_FALSE(call(mod, "cancel", {ScriptValue::fromInt(98765432)}).asBool());
}

// ========== system glue coverage ==========

TEST(SystemGlueRoundtripTest, GetCpuUsageSaneAfterWarmup) {
	auto mod = getModule("system");
	ASSERT_FALSE(mod.name.empty());

	auto first = call(mod, "getCpuUsage");
	EXPECT_TRUE(first.isInt()); // First call returns 0 (first-sampling baseline)
	std::this_thread::sleep_for(std::chrono::milliseconds(60));
	auto second = call(mod, "getCpuUsage");
	EXPECT_GE(second.asInt(), 0);
	EXPECT_LE(second.asInt(), 100);
}

TEST(SystemGlueRoundtripTest, GetDiskInfoWithPathReturnsSingleObject) {
	auto mod = getModule("system");
	ASSERT_FALSE(mod.name.empty());

	auto result = call(mod, "getDiskInfo", {ScriptValue::fromString("/")});
	ASSERT_TRUE(result.isObject());
	const auto* total = result.get("total");
	ASSERT_NE(total, nullptr);
	EXPECT_GT(total->asInt(), 0);
}

// xrandr parsing chain: getCommandOutput inherits PATH via popen("xrandr ..."); injecting a fake
// script drives the platform-layer parsing loop (connected/disconnected/primary/resolution)
#if defined(__linux__)
TEST(SystemGlueRoundtripTest, GetDisplayInfoParsesFakeXrandrOutput) {
	namespace fs = std::filesystem;
	auto fakeDir = fs::temp_directory_path() / "wg_fake_xrandr_bin";
	fs::create_directories(fakeDir);
	auto scriptPath = fakeDir / "xrandr";
	{
		std::ofstream out(scriptPath, std::ios::trunc);
		out << "#!/bin/sh\ncat <<'XRANDEOF'\n"
		    << "Screen 0: minimum 8 x 8, current 1920 x 1080, maximum 1920 x 1080\n"
		    << "XVFB-1 connected primary 1920x1080+0+0 (normal left inverted right x axis y axis) 0mm x 0mm\n"
		    << "HDMI-0 disconnected (normal left inverted right x axis y axis)\n"
		    << "XRANDEOF\n";
	}
	::chmod(scriptPath.c_str(), 0755);

	const char* oldPath = ::getenv("PATH");
	std::string saved = oldPath ? oldPath : "";
	::setenv("PATH", (fakeDir.string() + ":" + saved).c_str(), 1);

	auto mod = getModule("system");
	auto result = call(mod, "getDisplayInfo");

	::setenv("PATH", saved.c_str(), 1); // Restore PATH regardless of assertion outcome

	ASSERT_TRUE(result.isArray());
	ASSERT_EQ(result.size(), 1u); // Disconnected lines are skipped
	const auto& d = result.at(0);
	EXPECT_EQ(d.get("name")->asString(), "XVFB-1");
	EXPECT_EQ(d.get("index")->asInt(), 0);
	EXPECT_EQ(d.get("width")->asInt(), 1920);
	EXPECT_EQ(d.get("height")->asInt(), 1080);
	EXPECT_TRUE(d.get("isPrimary")->asBool());

	fs::remove_all(fakeDir);
}

// getNetworkAdapters full traversal (ifa_addr == nullptr continue branch occurs naturally on
// local loopback/link-layer entries)
TEST(SystemGlueRoundtripTest, GetNetworkAdaptersEnumerates) {
	auto mod = getModule("system");
	auto result = call(mod, "getNetworkAdapters");
	EXPECT_TRUE(result.isArray());
}
#endif // __linux__

// ========== generic human setConfig entry coverage ==========

namespace {
struct HumanConfigGuard {
	HumanMouseConfig mc = Human::mouse().getConfig();
	~HumanConfigGuard() { Human::setMouseConfig(mc); }
};
} // anonymous namespace

TEST(HumanSetConfigKeysTest, SetConfigMoveSpeedAndTypingVariance) {
	HumanConfigGuard guard;
	auto mod = getModule("human");
	ASSERT_FALSE(mod.name.empty());

	EXPECT_TRUE(call(mod, "setConfig", {ScriptValue::fromString("move_speed"),
		ScriptValue::fromFloat(2.5)}).isNull());
	auto cfg = call(mod, "getConfig");
	ASSERT_NE(cfg.get("move_speed"), nullptr);
	EXPECT_NEAR(cfg.get("move_speed")->asFloat(), 2.5, 1e-9);
	EXPECT_NEAR(Human::mouse().getConfig().maxMoveDuration, 150, 1e-9); // 300/2.5

	EXPECT_TRUE(call(mod, "setConfig", {ScriptValue::fromString("typing_variance"),
		ScriptValue::fromFloat(0.4)}).isNull());
	cfg = call(mod, "getConfig");
	ASSERT_NE(cfg.get("typing_variance"), nullptr);
	EXPECT_NEAR(cfg.get("typing_variance")->asFloat(), 0.4, 1e-9);

	// Unknown keys are silently ignored; missing args do not crash
	EXPECT_TRUE(call(mod, "setConfig", {ScriptValue::fromString("unknown_key"),
		ScriptValue::fromInt(1)}).isNull());
	EXPECT_TRUE(call(mod, "setConfig", {}).isNull());
}
