// AgentConfig unit tests: capability/mode derivation + TOML parsing sections + file load/save round trip.
//
// Coverage-gap background (gcovr: agent_config.cpp 45%, 78 uncovered lines): previously only one
// loadFromString case in cli_test.cpp existed; getCapabilities/getRunMode/loadFromFile/saveToFile
// were entirely uncovered, yet they are real production paths in agent.cpp
// (Agent::initialize derives RunMode, applyRemoteConfig writes back the config file).
//
// Regression pin: saveToFile originally omitted the [performance] section while loadFromString
// supports it -- user-tuned performance settings were silently erased when the runtime first
// wrote back its config (Agent::applyRemoteConfig -> saveToFile).
//
// Platform note: pure std::filesystem/fstream, full participation in Windows CI (no loopback
// skips, no live-machine observations). Parser behavior assertions pin the current implementation's real contract,
// not idealized cases: unknown keys/sections ignored, type mismatches ignored, unmatched quotes not stripped.

#include "wingman/runtime/config.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {

using wingman::runtime::AgentConfig;
using wingman::runtime::hasCapability;
using wingman::runtime::RunCapability;
using wingman::runtime::RunMode;

class AgentConfigTest : public ::testing::Test {
protected:
    // Per-case temp file path (pid in name to avoid cross-process collisions under ctest -j -- each case
    // is a separate process with the same sequence number, so deterministic names would let concurrent
    // processes read/write each other's data; in-process sequence avoids same-suite collisions;
    std::filesystem::path tempFile(const std::string& tag) {
        const auto base = std::filesystem::temp_directory_path();
        const auto path = base / ("wm-agent-config-" + tag + "-" +
            std::to_string(
#if defined(_WIN32)
                _getpid()
#else
                getpid()
#endif
            ) + "-" + std::to_string(++seq_) + ".tmp");
        files_.push_back(path);
        return path;
    }

    void TearDown() override {
        std::error_code ec;
        for (const auto& path : files_) {
            std::filesystem::remove(path, ec);
        }
    }

    int seq_ = 0;
    std::vector<std::filesystem::path> files_;
};

// ========== capability and mode derivation (real branch basis in agent.cpp) ==========

TEST_F(AgentConfigTest, DefaultsAreRemotePlusLocalIpcYieldingHybrid) {
    const AgentConfig config;
    EXPECT_TRUE(hasCapability(config.getCapabilities(), RunCapability::RemoteOutbound));
    EXPECT_TRUE(hasCapability(config.getCapabilities(), RunCapability::LocalIpc));
    EXPECT_FALSE(hasCapability(config.getCapabilities(), RunCapability::StandaloneScript));
    EXPECT_EQ(config.getRunMode(), RunMode::Hybrid);
}

TEST_F(AgentConfigTest, RemoteOnlyDerivesRemoteMode) {
    AgentConfig config;
    config.enableLocalIpc = false;
    EXPECT_EQ(config.getRunMode(), RunMode::Remote);
}

TEST_F(AgentConfigTest, StandaloneOnlyDerivesStandaloneMode) {
    AgentConfig config;
    config.enableRemote = false;
    config.enableLocalIpc = false;
    config.enableStandaloneScript = true;
    EXPECT_EQ(config.getCapabilities(), RunCapability::StandaloneScript);
    EXPECT_EQ(config.getRunMode(), RunMode::Standalone);
}

TEST_F(AgentConfigTest, LocalIpcOnlyIsUnknownMode) {
    // Only LocalIpc is a valid capability combination for a GUI-controlled runtime; the legacy RunMode has no matching value
    AgentConfig config;
    config.enableRemote = false;
    EXPECT_EQ(config.getRunMode(), RunMode::Unknown);
}

TEST_F(AgentConfigTest, NothingEnabledIsUnknownMode) {
    AgentConfig config;
    config.enableRemote = false;
    config.enableLocalIpc = false;
    config.enableStandaloneScript = false;
    EXPECT_EQ(config.getCapabilities(), RunCapability::None);
    EXPECT_EQ(config.getRunMode(), RunMode::Unknown);
}

TEST_F(AgentConfigTest, HybridTakesPrecedenceOverStandalone) {
    // getRunMode derivation order: Hybrid (remote + local IPC) takes priority over Standalone
    AgentConfig config;
    config.enableStandaloneScript = true;
    EXPECT_EQ(config.getRunMode(), RunMode::Hybrid);
}

// ========== loadFromString: section and type branches ==========

TEST_F(AgentConfigTest, EmptyStringYieldsAllDefaults) {
    const auto config = AgentConfig::loadFromString("");
    const AgentConfig defaults;
    EXPECT_EQ(config.enableRemote, defaults.enableRemote);
    EXPECT_EQ(config.enableLocalIpc, defaults.enableLocalIpc);
    EXPECT_EQ(config.enableStandaloneScript, defaults.enableStandaloneScript);
    EXPECT_EQ(config.remoteClient.serverIp, defaults.remoteClient.serverIp);
    EXPECT_EQ(config.remoteClient.serverPort, defaults.remoteClient.serverPort);
    EXPECT_EQ(config.debugger.listenPort, defaults.debugger.listenPort);
    EXPECT_EQ(config.logging.level, defaults.logging.level);
    EXPECT_EQ(config.performance.memoryLimitMb, defaults.performance.memoryLimitMb);
}

TEST_F(AgentConfigTest, GlobalCapabilityKeysParseTrueAndFalse) {
    const auto config = AgentConfig::loadFromString(R"(
        enable_remote = true
        enable_local_ipc = false
        enable_standalone_script = true
    )");
    EXPECT_TRUE(config.enableRemote);
    EXPECT_FALSE(config.enableLocalIpc);
    EXPECT_TRUE(config.enableStandaloneScript);
}

TEST_F(AgentConfigTest, GlobalSectionIsAliasForTopLevel) {
    const auto config = AgentConfig::loadFromString(R"(
        [global]
        enable_remote = false
        enable_local_ipc = false
        enable_standalone_script = true
    )");
    EXPECT_FALSE(config.enableRemote);
    EXPECT_FALSE(config.enableLocalIpc);
    EXPECT_TRUE(config.enableStandaloneScript);
}

TEST_F(AgentConfigTest, RemoteSectionParsesIntsAndStrings) {
    const auto config = AgentConfig::loadFromString(R"(
        [remote]
        server_ip = "10.1.2.3"
        server_port = 9527
        reconnect_interval = 7
        max_reconnect_interval = 120
        heartbeat_interval = 15
        connect_timeout = 3
        register_token = "tok-123"
        challenge_auth = true
    )");
    EXPECT_EQ(config.remoteClient.serverIp, "10.1.2.3");
    EXPECT_EQ(config.remoteClient.serverPort, 9527);
    EXPECT_EQ(config.remoteClient.reconnectInterval, 7);
    EXPECT_EQ(config.remoteClient.maxReconnectInterval, 120);
    EXPECT_EQ(config.remoteClient.heartbeatInterval, 15);
    EXPECT_EQ(config.remoteClient.connectTimeout, 3);
    EXPECT_EQ(config.remoteClient.registerToken, "tok-123");
    EXPECT_TRUE(config.remoteClient.useChallengeAuth);
}

TEST_F(AgentConfigTest, DebuggerSectionParsesBoolsAndInt) {
    const auto config = AgentConfig::loadFromString(R"(
        [debugger]
        enable = false
        wait_for_ide = true
        listen_port = 7777
    )");
    EXPECT_FALSE(config.debugger.enable);
    EXPECT_TRUE(config.debugger.waitForIde);
    EXPECT_EQ(config.debugger.listenPort, 7777);
}

TEST_F(AgentConfigTest, LoggingSectionParsesBoolAndStrings) {
    const auto config = AgentConfig::loadFromString(R"(
        [logging]
        console = false
        level = "debug"
        file = "agent.log"
    )");
    EXPECT_FALSE(config.logging.console);
    EXPECT_EQ(config.logging.level, "debug");
    EXPECT_EQ(config.logging.file, "agent.log");
}

TEST_F(AgentConfigTest, PerformanceSectionParsesInts) {
    const auto config = AgentConfig::loadFromString(R"(
        [performance]
        screenshot_cache_size = 32
        match_thread_pool_size = 8
        memory_limit_mb = 1024
    )");
    EXPECT_EQ(config.performance.screenshotCacheSize, 32);
    EXPECT_EQ(config.performance.matchThreadPoolSize, 8);
    EXPECT_EQ(config.performance.memoryLimitMb, 1024);
}

TEST_F(AgentConfigTest, UpdateSectionParses) {
    const auto config = AgentConfig::loadFromString(R"(
        [update]
        enabled = true
        base_url = "http://192.168.1.10:9527"
        channel = "beta"
        platform = "macos"
        arch = "arm64"
        poll_interval_seconds = 900
        download_dir = "updates/staging"
    )");
    EXPECT_TRUE(config.update.enabled);
    EXPECT_EQ(config.update.baseUrl, "http://192.168.1.10:9527");
    EXPECT_EQ(config.update.channel, "beta");
    EXPECT_EQ(config.update.platform, "macos");
    EXPECT_EQ(config.update.arch, "arm64");
    EXPECT_EQ(config.update.pollIntervalSeconds, 900);
    EXPECT_EQ(config.update.downloadDir, "updates/staging");
}

TEST_F(AgentConfigTest, UpdateSectionDisabledByDefault) {
    const auto config = AgentConfig::loadFromString(R"(
        [update]
        base_url = "http://192.168.1.10:9527"
    )");
    EXPECT_FALSE(config.update.enabled);
    EXPECT_EQ(config.update.baseUrl, "http://192.168.1.10:9527");
    EXPECT_EQ(config.update.channel, "stable");
    EXPECT_TRUE(config.update.platform.empty());
    EXPECT_TRUE(config.update.arch.empty());
    EXPECT_EQ(config.update.pollIntervalSeconds, 3600);
    EXPECT_TRUE(config.update.downloadDir.empty());
}

TEST_F(AgentConfigTest, StandaloneSectionParsesScriptDir) {
    const auto config = AgentConfig::loadFromString(R"(
        [standalone]
        script_dir = "scripts/custom"
    )");
    EXPECT_EQ(config.standalone.scriptDir, "scripts/custom");
}

TEST_F(AgentConfigTest, InlineCommentInsideQuotesIsPreserved) {
    // stripInlineComment cuts '#' only outside quotes; '#' inside a value is part of it
    const auto config = AgentConfig::loadFromString(R"(
        [remote]
        register_token = "tok#value"
    )");
    EXPECT_EQ(config.remoteClient.registerToken, "tok#value");
}

TEST_F(AgentConfigTest, UnquoteOnlyStripsPairedQuotes) {
    const auto config = AgentConfig::loadFromString(R"(
        [logging]
        level = "debug"
        file = agent-unquoted.log
    )");
    EXPECT_EQ(config.logging.level, "debug");
    // Values without quotes: kept verbatim (no error)
    EXPECT_EQ(config.logging.file, "agent-unquoted.log");
}

TEST_F(AgentConfigTest, UnknownKeysAndSectionsAreIgnored) {
    // Current parser contract: unrecognized sections/keys are silently ignored (no error, no field set)
    const auto config = AgentConfig::loadFromString(R"(
        [unknown_section]
        mystery_key = 42
        [remote]
        unknown_remote_key = "x"
        server_port = 9001
    )");
    EXPECT_EQ(config.remoteClient.serverPort, 9001);
    EXPECT_EQ(config.remoteClient.serverIp, AgentConfig{}.remoteClient.serverIp);
}

TEST_F(AgentConfigTest, WrongTypeValueKeepsDefault) {
    // Type mismatch (non-numeric string for an int key) takes the string branch, which has no such key
    // -> silently ignored and default retained. This is the implemented contract (tolerant, not erroring).
    const auto config = AgentConfig::loadFromString(R"(
        [remote]
        server_port = not-a-number
    )");
    EXPECT_EQ(config.remoteClient.serverPort, AgentConfig{}.remoteClient.serverPort);
}

TEST_F(AgentConfigTest, OutOfRangeIntegerThrows) {
    // std::stoi throws std::out_of_range for out-of-range numeric strings and the parser does not catch it;
    // production Agent::initialize falls back to default config in its catch, pinning the parser-layer contract here
    EXPECT_THROW(
        AgentConfig::loadFromString("[remote]\nserver_port = 99999999999999999999"),
        std::exception);
}

// ========== loadFromFile / saveToFile ==========

TEST_F(AgentConfigTest, LoadFromNonexistentFileThrowsWithPathInMessage) {
    const auto path = tempFile("missing");
    try {
        AgentConfig::loadFromFile(path.string());
        FAIL() << "expected std::runtime_error";
    } catch (const std::runtime_error& e) {
        EXPECT_NE(std::string(e.what()).find(path.string()), std::string::npos)
            << "error message should contain the path: " << e.what();
    }
}

TEST_F(AgentConfigTest, SaveToUnwritableDirectoryReturnsFalse) {
    AgentConfig config;
    const auto dir = tempFile("dir"); // A subpath under a nonexistent directory
    EXPECT_FALSE(config.saveToFile((dir / "nested" / "config.toml").string()));
}

TEST_F(AgentConfigTest, SaveThenLoadRoundTripsAllPersistedSections) {
    AgentConfig config;
    config.enableRemote = false;
    config.enableLocalIpc = true;
    config.enableStandaloneScript = true;
    config.remoteClient.serverIp = "192.168.7.7";
    config.remoteClient.serverPort = 9443;
    config.remoteClient.reconnectInterval = 11;
    config.remoteClient.maxReconnectInterval = 300;
    config.remoteClient.heartbeatInterval = 10;
    config.remoteClient.connectTimeout = 4;
    config.remoteClient.registerToken = "secret#token";
    config.remoteClient.useChallengeAuth = true;
    config.standalone.scriptDir = "scripts/rt";
    config.debugger.enable = false;
    config.debugger.listenPort = 7654;
    config.debugger.waitForIde = true;
    config.logging.console = false;
    config.logging.level = "warn";
    config.logging.file = "rt-agent.log";
    config.performance.screenshotCacheSize = 64;
    config.performance.matchThreadPoolSize = 9;
    config.performance.memoryLimitMb = 2048;

    const auto path = tempFile("roundtrip");
    ASSERT_TRUE(config.saveToFile(path.string()));

    const auto loaded = AgentConfig::loadFromFile(path.string());
    EXPECT_EQ(loaded.enableRemote, config.enableRemote);
    EXPECT_EQ(loaded.enableLocalIpc, config.enableLocalIpc);
    EXPECT_EQ(loaded.enableStandaloneScript, config.enableStandaloneScript);
    EXPECT_EQ(loaded.remoteClient.serverIp, config.remoteClient.serverIp);
    EXPECT_EQ(loaded.remoteClient.serverPort, config.remoteClient.serverPort);
    EXPECT_EQ(loaded.remoteClient.reconnectInterval, config.remoteClient.reconnectInterval);
    EXPECT_EQ(loaded.remoteClient.maxReconnectInterval, config.remoteClient.maxReconnectInterval);
    EXPECT_EQ(loaded.remoteClient.heartbeatInterval, config.remoteClient.heartbeatInterval);
    EXPECT_EQ(loaded.remoteClient.connectTimeout, config.remoteClient.connectTimeout);
    EXPECT_EQ(loaded.remoteClient.registerToken, config.remoteClient.registerToken);
    EXPECT_EQ(loaded.remoteClient.useChallengeAuth, config.remoteClient.useChallengeAuth);
    EXPECT_EQ(loaded.standalone.scriptDir, config.standalone.scriptDir);
    EXPECT_EQ(loaded.debugger.enable, config.debugger.enable);
    EXPECT_EQ(loaded.debugger.listenPort, config.debugger.listenPort);
    EXPECT_EQ(loaded.debugger.waitForIde, config.debugger.waitForIde);
    EXPECT_EQ(loaded.logging.console, config.logging.console);
    EXPECT_EQ(loaded.logging.level, config.logging.level);
    EXPECT_EQ(loaded.logging.file, config.logging.file);
    EXPECT_EQ(loaded.performance.screenshotCacheSize, config.performance.screenshotCacheSize);
    EXPECT_EQ(loaded.performance.matchThreadPoolSize, config.performance.matchThreadPoolSize);
    EXPECT_EQ(loaded.performance.memoryLimitMb, config.performance.memoryLimitMb);
}

TEST_F(AgentConfigTest, SaveToFilePersistsPerformanceSection) {
    // Regression pin: saveToFile once omitted [performance], silently erasing user-tuned values on the
    // runtime config write-back (Agent::applyRemoteConfig)
    AgentConfig config;
    config.performance.screenshotCacheSize = 48;
    config.performance.matchThreadPoolSize = 6;
    config.performance.memoryLimitMb = 4096;

    const auto path = tempFile("perf");
    ASSERT_TRUE(config.saveToFile(path.string()));

    std::ifstream in(path);
    const std::string content((std::istreambuf_iterator<char>(in)),
        std::istreambuf_iterator<char>());
    EXPECT_NE(content.find("[performance]"), std::string::npos)
        << "saved config must contain [performance] section:\n" << content;

    const auto loaded = AgentConfig::loadFromFile(path.string());
    EXPECT_EQ(loaded.performance.screenshotCacheSize, 48);
    EXPECT_EQ(loaded.performance.matchThreadPoolSize, 6);
    EXPECT_EQ(loaded.performance.memoryLimitMb, 4096);
}

TEST_F(AgentConfigTest, SaveToFilePersistsUpdateSection) {
    // Same class of regression pin as [performance]: saveToFile omitting [update] would silently erase user
    // configured update settings on the runtime's first config write-back
    AgentConfig config;
    config.update.enabled = true;
    config.update.baseUrl = "http://192.168.1.10:9527";
    config.update.channel = "beta";
    config.update.arch = "arm64";
    config.update.pollIntervalSeconds = 1800;
    config.update.downloadDir = "updates/staging";

    const auto path = tempFile("update");
    ASSERT_TRUE(config.saveToFile(path.string()));

    std::ifstream in(path);
    const std::string content((std::istreambuf_iterator<char>(in)),
        std::istreambuf_iterator<char>());
    EXPECT_NE(content.find("[update]"), std::string::npos)
        << "saved config must contain [update] section:\n" << content;

    const auto loaded = AgentConfig::loadFromFile(path.string());
    EXPECT_TRUE(loaded.update.enabled);
    EXPECT_EQ(loaded.update.baseUrl, "http://192.168.1.10:9527");
    EXPECT_EQ(loaded.update.channel, "beta");
    EXPECT_EQ(loaded.update.arch, "arm64");
    EXPECT_EQ(loaded.update.pollIntervalSeconds, 1800);
    EXPECT_EQ(loaded.update.downloadDir, "updates/staging");
}

TEST_F(AgentConfigTest, DefaultConfigSavesAndReloadsIdentical) {
    // Agent::initialize first-run path: missing file -> write default config -> read back next launch
    const AgentConfig defaults;
    const auto path = tempFile("default");
    ASSERT_TRUE(defaults.saveToFile(path.string()));

    const auto loaded = AgentConfig::loadFromFile(path.string());
    EXPECT_EQ(loaded.enableRemote, defaults.enableRemote);
    EXPECT_EQ(loaded.enableLocalIpc, defaults.enableLocalIpc);
    EXPECT_EQ(loaded.enableStandaloneScript, defaults.enableStandaloneScript);
    EXPECT_EQ(loaded.remoteClient.serverIp, defaults.remoteClient.serverIp);
    EXPECT_EQ(loaded.remoteClient.serverPort, defaults.remoteClient.serverPort);
    EXPECT_EQ(loaded.debugger.listenPort, defaults.debugger.listenPort);
    EXPECT_EQ(loaded.logging.level, defaults.logging.level);
    EXPECT_EQ(loaded.performance.screenshotCacheSize, defaults.performance.screenshotCacheSize);
    EXPECT_EQ(loaded.performance.memoryLimitMb, defaults.performance.memoryLimitMb);
    EXPECT_EQ(loaded.getRunMode(), defaults.getRunMode());
}

// ========== Save/Load with performance section symmetry ==========

TEST_F(AgentConfigTest, SaveToFileWritesPerformanceSectionAlways) {
    // Ensure saveToFile always writes the [performance] section; this contract is pinned by tests to
    // prevent regression: if loadFromString supports [performance] but saveToFile stops writing it,
    // user-tuned performance settings would be silently erased on the runtime's first write-back.
    AgentConfig config;
    config.performance.screenshotCacheSize = 48;
    config.performance.matchThreadPoolSize = 6;
    config.performance.memoryLimitMb = 4096;

    const auto path = tempFile("perf-always");
    ASSERT_TRUE(config.saveToFile(path.string()));

    std::ifstream in(path);
    const std::string content((std::istreambuf_iterator<char>(in)),
        std::istreambuf_iterator<char>());
    // [performance] must be present in the saved file
    EXPECT_NE(content.find("[performance]"), std::string::npos)
        << "saved config must contain [performance] section:\n" << content;
}

TEST_F(AgentConfigTest, LoadFromFileWithPerformanceSection) {
    // loadFromFile goes through loadFromString; if the config file contains a [performance] section,
    // its three integer keys should be parsed and restored correctly.
    AgentConfig config;
    config.performance.screenshotCacheSize = 32;
    config.performance.matchThreadPoolSize = 8;
    config.performance.memoryLimitMb = 1024;

    const auto path = tempFile("perf-load");
    ASSERT_TRUE(config.saveToFile(path.string()));

    const auto loaded = AgentConfig::loadFromFile(path.string());
    EXPECT_EQ(loaded.performance.screenshotCacheSize, 32);
    EXPECT_EQ(loaded.performance.matchThreadPoolSize, 8);
    EXPECT_EQ(loaded.performance.memoryLimitMb, 1024);
}

TEST_F(AgentConfigTest, SaveRoundtripWithAllSectionsIncludingPerformance) {
    // Real production chain: Agent::initialize -> loadFromFile -> applyRemoteConfig -> saveToFile
    // All sections, including [performance], must remain symmetric.
    AgentConfig config;
    config.enableRemote = false;
    config.enableLocalIpc = true;
    config.enableStandaloneScript = true;
    config.remoteClient.serverIp = "10.0.0.1";
    config.remoteClient.serverPort = 12345;
    config.remoteClient.reconnectInterval = 30;
    config.remoteClient.maxReconnectInterval = 120;
    config.remoteClient.heartbeatInterval = 10;
    config.remoteClient.registerToken = "tok#val";
    config.standalone.scriptDir = "scripts/rt";
    config.debugger.enable = true;
    config.debugger.listenPort = 8901;
    config.debugger.waitForIde = false;
    config.logging.console = true;
    config.logging.level = "info";
    config.logging.file = "agent.log";
    config.performance.screenshotCacheSize = 64;
    config.performance.matchThreadPoolSize = 4;
    config.performance.memoryLimitMb = 512;

    const auto path = tempFile("full-roundtrip");
    ASSERT_TRUE(config.saveToFile(path.string()));

    const auto loaded = AgentConfig::loadFromFile(path.string());
    EXPECT_EQ(loaded.enableRemote, config.enableRemote);
    EXPECT_EQ(loaded.enableLocalIpc, config.enableLocalIpc);
    EXPECT_EQ(loaded.enableStandaloneScript, config.enableStandaloneScript);
    EXPECT_EQ(loaded.remoteClient.serverIp, config.remoteClient.serverIp);
    EXPECT_EQ(loaded.remoteClient.serverPort, config.remoteClient.serverPort);
    EXPECT_EQ(loaded.remoteClient.reconnectInterval, config.remoteClient.reconnectInterval);
    EXPECT_EQ(loaded.remoteClient.maxReconnectInterval, config.remoteClient.maxReconnectInterval);
    EXPECT_EQ(loaded.remoteClient.heartbeatInterval, config.remoteClient.heartbeatInterval);
    EXPECT_EQ(loaded.remoteClient.registerToken, config.remoteClient.registerToken);
    EXPECT_EQ(loaded.standalone.scriptDir, config.standalone.scriptDir);
    EXPECT_EQ(loaded.debugger.enable, config.debugger.enable);
    EXPECT_EQ(loaded.debugger.listenPort, config.debugger.listenPort);
    EXPECT_EQ(loaded.debugger.waitForIde, config.debugger.waitForIde);
    EXPECT_EQ(loaded.logging.console, config.logging.console);
    EXPECT_EQ(loaded.logging.level, config.logging.level);
    EXPECT_EQ(loaded.logging.file, config.logging.file);
    // performance keys: saveToFile writes screenshot_cache_size / match_thread_pool_size / memory_limit_mb
    // loadFromString reads screenshot_cache_size / match_thread_pool_size / memory_limit_mb
    EXPECT_EQ(loaded.performance.screenshotCacheSize, config.performance.screenshotCacheSize);
    EXPECT_EQ(loaded.performance.matchThreadPoolSize, config.performance.matchThreadPoolSize);
    EXPECT_EQ(loaded.performance.memoryLimitMb, config.performance.memoryLimitMb);
}

} // namespace
