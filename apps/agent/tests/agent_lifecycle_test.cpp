#include "agent_loopback_test_common.hpp"

// ========== lifecycle / applyRemoteConfig (all platforms, no socket dependency) ==========

class AgentLifecycleTest : public ::testing::Test {
protected:
    void SetUp() override {
        EventBuffer::instance().setRemoteSink(nullptr);
        EventBuffer::instance().clear();
    }

    void TearDown() override {
        // Agent destruction goes through shutdown (including removing the remote sink); this fallback
        // prevents a self-created Agent leaking into later cases
        EventBuffer::instance().setRemoteSink(nullptr);
        EventBuffer::instance().clear();
        std::error_code ec;
        for (const auto& path : files_) {
            fs::remove(path, ec);
        }
    }

    fs::path tempFile(const std::string& tag) {
        const auto path = fs::path(tempPath(tag));
        files_.push_back(path);
        return path;
    }

    std::vector<fs::path> files_;
};

TEST_F(AgentLifecycleTest, InitializeNoCapabilitiesYieldsUnknownModeAndNullComponents) {
    Agent agent;
    ASSERT_TRUE(agent.initialize(makeApiConfig(false, false)));
    EXPECT_EQ(agent.getMode(), RunMode::Unknown);
    EXPECT_EQ(agent.getRemoteClient(), nullptr);
    EXPECT_EQ(agent.getStandaloneMode(), nullptr);
    EXPECT_FALSE(agent.isRunning());
    const auto& config = agent.getConfig();
    EXPECT_FALSE(config.enableRemote);
    EXPECT_FALSE(config.enableLocalIpc);
    EXPECT_FALSE(config.enableStandaloneScript);
}

TEST_F(AgentLifecycleTest, InitializeRemoteOnlyCreatesRemoteClientOnly) {
    Agent agent;
    ASSERT_TRUE(agent.initialize(makeApiConfig(true, false)));
    EXPECT_EQ(agent.getMode(), RunMode::Remote);
    EXPECT_NE(agent.getRemoteClient(), nullptr);
    EXPECT_EQ(agent.getStandaloneMode(), nullptr);
}

TEST_F(AgentLifecycleTest, InitializeLocalIpcOnlyCreatesStandaloneOnly) {
    // LocalIpc needs a StandaloneMode instance to host the RPC handler (agent.cpp:163 comment),
    // but a LocalIpc-only capability set has no legacy RunMode value -> Unknown
    Agent agent;
    AgentConfig config = makeApiConfig(false, false);
    config.enableLocalIpc = true;
    // No start() in this suite: only verify initialize's component derivation (endpoint binding is in the loopback group)
    ASSERT_TRUE(agent.initialize(config));
    EXPECT_EQ(agent.getMode(), RunMode::Unknown);
    EXPECT_EQ(agent.getRemoteClient(), nullptr);
    EXPECT_NE(agent.getStandaloneMode(), nullptr);
}

TEST_F(AgentLifecycleTest, InitializeStandaloneOnlyYieldsStandaloneMode) {
    Agent agent;
    ASSERT_TRUE(agent.initialize(makeApiConfig(false, true)));
    EXPECT_EQ(agent.getMode(), RunMode::Standalone);
    EXPECT_EQ(agent.getRemoteClient(), nullptr);
    EXPECT_NE(agent.getStandaloneMode(), nullptr);
}

TEST_F(AgentLifecycleTest, InitializeFromMissingPathWritesDefaultConfigFile) {
    // First-run path: missing file -> default config in effect and written to disk, readable on next launch
    Agent agent;
    const auto path = tempFile("first-run");
    ASSERT_TRUE(agent.initialize(path.string()));
    EXPECT_TRUE(fs::exists(path));

    const auto reloaded = AgentConfig::loadFromFile(path.string());
    const AgentConfig defaults;
    EXPECT_EQ(reloaded.enableRemote, defaults.enableRemote);
    EXPECT_EQ(reloaded.enableLocalIpc, defaults.enableLocalIpc);
    EXPECT_EQ(reloaded.remoteClient.serverPort, defaults.remoteClient.serverPort);
    EXPECT_EQ(reloaded.getRunMode(), defaults.getRunMode());
}

TEST_F(AgentLifecycleTest, InitializeFromExistingPathLoadsFileConfig) {
    AgentConfig seed = makeApiConfig(false, true);
    seed.enableLocalIpc = true;
    seed.remoteClient.serverIp = "10.2.3.4";
    seed.remoteClient.serverPort = 9527;
    const auto path = tempFile("seeded");
    ASSERT_TRUE(seed.saveToFile(path.string()));

    Agent agent;
    ASSERT_TRUE(agent.initialize(path.string()));
    EXPECT_EQ(agent.getConfig().enableRemote, false);
    EXPECT_EQ(agent.getConfig().enableStandaloneScript, true);
    EXPECT_EQ(agent.getConfig().remoteClient.serverIp, "10.2.3.4");
    EXPECT_EQ(agent.getConfig().remoteClient.serverPort, 9527);
    EXPECT_EQ(agent.getMode(), RunMode::Standalone);
}

TEST_F(AgentLifecycleTest, ShutdownWithoutInitializeIsSafe) {
    Agent agent;
    agent.shutdown();
    agent.shutdown(); // Idempotent
    EXPECT_FALSE(agent.isRunning());
}

TEST_F(AgentLifecycleTest, StartStopWithoutComponentsSucceeds) {
    // Agent with no capabilities: start has nothing to launch but still returns true; running is set/reset
    Agent agent;
    ASSERT_TRUE(agent.initialize(makeApiConfig(false, false)));
    EXPECT_TRUE(agent.start());
    EXPECT_TRUE(agent.isRunning());
    agent.stop();
    EXPECT_FALSE(agent.isRunning());
}

TEST_F(AgentLifecycleTest, StartWithStandaloneCapabilityRunsStandalone) {
    Agent agent;
    ASSERT_TRUE(agent.initialize(makeApiConfig(false, true)));
    EXPECT_TRUE(agent.start());
    EXPECT_TRUE(agent.isRunning());
    ASSERT_NE(agent.getStandaloneMode(), nullptr);
    EXPECT_TRUE(agent.getStandaloneMode()->isRunning());
    agent.stop();
    EXPECT_FALSE(agent.getStandaloneMode()->isRunning());
    EXPECT_FALSE(agent.isRunning());
}

TEST_F(AgentLifecycleTest, StartWithUnreachableRemoteFailsStartButKeepsRunningContract) {
    // Contract pin: start sets running before starting components; a remote start failure only affects the
    // return value, the agent remains running (GUI can show link degradation), and stop still cleans up
    Agent agent;
    ASSERT_TRUE(agent.initialize(makeApiConfig(true, false)));
    EXPECT_FALSE(agent.start());
    EXPECT_TRUE(agent.isRunning());
    EXPECT_FALSE(agent.getRemoteClient()->isConnected());
    agent.stop();
    EXPECT_FALSE(agent.isRunning());
}

TEST_F(AgentLifecycleTest, ApplyRemoteConfigWithoutRemoteFails) {
    Agent agent; // Not initialized: no remoteClient
    AgentConfig seed = makeApiConfig(false, false);
    EXPECT_EQ(agent.applyRemoteConfig(seed.remoteClient),
        "远程出站未启用，无法应用远程配置");  // i18n-keep

    ASSERT_TRUE(agent.initialize(seed)); // LocalIpc-only also has no remoteClient
    EXPECT_EQ(agent.applyRemoteConfig(seed.remoteClient),
        "远程出站未启用，无法应用远程配置");  // i18n-keep
}

TEST_F(AgentLifecycleTest, ApplyRemoteConfigPersistsViaConfigPath) {
    const auto path = tempFile("apply-file");
    // Seed config with LocalIpc explicitly off: initialize(path) writes defaults when the file is missing
    // (defaults include LocalIpc), and a later start() would bind the real XDG production endpoint
    const AgentConfig seed = makeApiConfig(true, false);
    ASSERT_TRUE(seed.saveToFile(path.string()));
    Agent agent;
    ASSERT_TRUE(agent.initialize(path.string()));
    ASSERT_TRUE(agent.getConfig().enableRemote);
    ASSERT_FALSE(agent.getConfig().enableLocalIpc);

    AgentConfig next;
    next.enableRemote = true;
    next.enableLocalIpc = false;
    next.remoteClient.serverIp = "10.9.9.9";
    next.remoteClient.serverPort = 4001;
    next.remoteClient.registerToken = "tok-1";
    EXPECT_EQ(agent.applyRemoteConfig(next.remoteClient), "");

    EXPECT_EQ(agent.getConfig().remoteClient.serverIp, "10.9.9.9");
    EXPECT_EQ(agent.getConfig().remoteClient.serverPort, 4001);
    EXPECT_EQ(agent.getConfig().remoteClient.registerToken, "tok-1");

    // Persisted to disk: readable after restart
    const auto reloaded = AgentConfig::loadFromFile(path.string());
    EXPECT_EQ(reloaded.remoteClient.serverIp, "10.9.9.9");
    EXPECT_EQ(reloaded.remoteClient.serverPort, 4001);
    EXPECT_EQ(reloaded.remoteClient.registerToken, "tok-1");
}

TEST_F(AgentLifecycleTest, ApplyRemoteConfigWithoutConfigPathStillApplies) {
    // Constructed via initialize(AgentConfig) (empty configPath): memory only, not written to disk
    Agent agent;
    ASSERT_TRUE(agent.initialize(makeApiConfig(true, false)));

    AgentConfig next;
    next.remoteClient.serverIp = "10.5.5.5";
    next.remoteClient.serverPort = 4002;
    EXPECT_EQ(agent.applyRemoteConfig(next.remoteClient), "");
    EXPECT_EQ(agent.getConfig().remoteClient.serverIp, "10.5.5.5");
    EXPECT_EQ(agent.getConfig().remoteClient.serverPort, 4002);
}

TEST_F(AgentLifecycleTest, ApplyRemoteConfigReportsPersistenceFailure) {
    Agent agent;
    const auto dir = tempFile("dir"); // A subpath under a nonexistent directory
    const auto path = dir / "nested" / "config.toml";
    ASSERT_TRUE(agent.initialize(path.string()));

    AgentConfig next;
    next.remoteClient.serverIp = "10.6.6.6";
    next.remoteClient.serverPort = 4003;
    // Config applied in memory but write-back fails -> explicit partial-success error string
    EXPECT_EQ(agent.applyRemoteConfig(next.remoteClient),
        "配置已应用（本次运行生效），但写入配置文件失败");  // i18n-keep
    EXPECT_EQ(agent.getConfig().remoteClient.serverIp, "10.6.6.6");
    EXPECT_EQ(agent.getConfig().remoteClient.serverPort, 4003);
}

TEST_F(AgentLifecycleTest, ApplyRemoteConfigWhileRunningReportsDeferredReconnect) {
    // Config changed while running + new address unreachable (normal): config is persisted as usual,
    // reconnection is left to a retry after restart. Always use 127.0.0.1 + a released port for
    // instant ECONNREFUSED; a non-routable IP's SYN retries can hang a synchronous connect for a long time (measured)
    const auto path = tempFile("apply-running");
    const AgentConfig seed = makeApiConfig(true, false);
    ASSERT_TRUE(seed.saveToFile(path.string()));
    Agent agent;
    ASSERT_TRUE(agent.initialize(path.string()));
    EXPECT_FALSE(agent.start()); // Initial address is already unreachable, but the running contract holds
    ASSERT_TRUE(agent.isRunning());

    AgentConfig next;
    next.remoteClient.serverIp = "127.0.0.1";
    const auto newPort = static_cast<int>(findFreePort());
    next.remoteClient.serverPort = newPort;
    EXPECT_EQ(agent.applyRemoteConfig(next.remoteClient),
        "远程客户端已按新配置写入，但连接启动失败（将在重启后重试）");  // i18n-keep
    EXPECT_EQ(agent.getConfig().remoteClient.serverPort, newPort);

    // Config persisted even though the connection did not start
    const auto reloaded = AgentConfig::loadFromFile(path.string());
    EXPECT_EQ(reloaded.remoteClient.serverPort, newPort);
    agent.stop();
}

TEST_F(AgentLifecycleTest, ApplyRemoteConfigWhileRunningReportsReconnectAndPersistFailure) {
    // Double failure: unreachable new address + unwritable config file path -> most severe error string
    const auto dir = tempFile("dir2");
    const auto path = dir / "nested" / "config.toml";
    Agent agent;
    ASSERT_TRUE(agent.initialize(path.string())); // Default config (remote on, LocalIpc on)
    // Under the LocalIpc capability start() binds the default endpoint; disable it explicitly to avoid touching the real production socket
    AgentConfig disabled = agent.getConfig();
    // The default endpoint 8888 is occupied by an external service on some machines -- a successful connect would make start()
    // take the success branch and miss the "initial address unreachable" prerequisite. Same approach as the previous case: 127.0.0.1 +
    // a released port makes the destination unreachable by construction
    disabled.remoteClient.serverPort = static_cast<int>(findFreePort());
    disabled.enableLocalIpc = false;
    ASSERT_TRUE(agent.initialize(disabled));
    EXPECT_FALSE(agent.start());
    ASSERT_TRUE(agent.isRunning());

    AgentConfig next;
    next.remoteClient.serverIp = "127.0.0.1";
    const auto newPort = static_cast<int>(findFreePort());
    next.remoteClient.serverPort = newPort;
    EXPECT_EQ(agent.applyRemoteConfig(next.remoteClient),
        "远程客户端连接启动失败，且写入配置文件失败");  // i18n-keep
    EXPECT_EQ(agent.getConfig().remoteClient.serverPort, newPort); // Memory still in effect
    agent.stop();
}

TEST_F(AgentLifecycleTest, ShutdownStopsComponentsAndClearsState) {
    Agent agent;
    ASSERT_TRUE(agent.initialize(makeApiConfig(false, true)));
    EXPECT_TRUE(agent.start());
    ASSERT_NE(agent.getStandaloneMode(), nullptr);

    agent.shutdown();
    EXPECT_FALSE(agent.isRunning());
    EXPECT_EQ(agent.getStandaloneMode(), nullptr);
    EXPECT_EQ(agent.getRemoteClient(), nullptr);
    agent.shutdown(); // Idempotent
}
