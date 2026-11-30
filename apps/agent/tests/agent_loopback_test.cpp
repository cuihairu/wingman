#include "agent_loopback_test_common.hpp"

// ========== Agent wiring loopback (POSIX: local IPC + agentcore protocol) ==========

#ifndef _WIN32

namespace {

// The LocalIpcServer assembled by the Agent uses the default endpoint
// (XDG_RUNTIME_DIR/wingman.sock); each case redirects XDG/TMPDIR to a private
// directory, connects directly with a minimal client, and drives the full GUI
// request chain
class LoopbackIpcClient {
public:
    explicit LoopbackIpcClient(const std::string& endpoint) : endpoint_(endpoint) {
        wingman::ipc::IpcConfig config;
        config.serverName = endpoint;
        channel_ = wingman::ipc::IpcFactory::createClient(config);
    }

    bool connect() {
        if (!channel_ || !channel_->connect(endpoint_)) {
            return false;
        }
        channel_->setMessageCallback([this](const wingman::ipc::IpcMessage& message) {
            if (message.type != wingman::ipc::IpcMessageType::Response) {
                return;
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                responses_.push_back(message);
            }
            cv_.notify_all();
        });
        channel_->startReceiving();
        return true;
    }

    uint64_t call(const std::string& method, const std::string& payload = "{}") {
        return channel_ ? channel_->sendRequest(method, payload) : 0;
    }

    std::optional<wingman::ipc::IpcMessage> awaitResponse(
        uint64_t id, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!cv_.wait_for(lock, timeout, [&] {
                return std::any_of(responses_.begin(), responses_.end(),
                    [id](const auto& m) { return m.id == id; });
            })) {
            return std::nullopt;
        }
        for (auto it = responses_.begin(); it != responses_.end(); ++it) {
            if (it->id == id) {
                wingman::ipc::IpcMessage matched = *it;
                responses_.erase(it);
                return matched;
            }
        }
        return std::nullopt;
    }

    void disconnect() {
        if (channel_) {
            channel_->disconnect();
        }
    }

private:
    std::string endpoint_;
    std::unique_ptr<wingman::ipc::IIpcChannel> channel_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<wingman::ipc::IpcMessage> responses_;
};

} // namespace

class AgentLoopbackTest : public ::testing::Test {
protected:
    void SetUp() override {
        wingman::lua::registerLuaEngine(); // idempotent: script cases need a real Lua engine
        EventBuffer::instance().setRemoteSink(nullptr);
        EventBuffer::instance().clear();

        // XDG/TMPDIR redirection: Agent::start() with an empty endpoint ->
        // IpcFactory::getDefaultEndpoint() reads the env vars -> per-case private
        // directory, so sockets neither collide nor leak
        for (const char* name : {"XDG_RUNTIME_DIR", "TMPDIR"}) {
            const char* old = std::getenv(name);
            hadEnv_[name] = old != nullptr;
            savedEnv_[name] = old ? std::string(old) : std::string();
        }
        runtimeDir_ = tempPath("xdg");
        std::filesystem::create_directories(runtimeDir_);
        setenv("XDG_RUNTIME_DIR", runtimeDir_.c_str(), 1);
        // The macOS branch concatenates TMPDIR + "wingman.sock" directly; the
        // convention requires a trailing slash
        setenv("TMPDIR", (runtimeDir_.string() + "/").c_str(), 1);

        port_ = findFreePort();

        server_ = createTcpServer();
        server_->setMessageHandler([this](const MessagePtr& msg) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                serverMessages_.push_back(msg);
            }
            cv_.notify_all();
        });
        ASSERT_TRUE(server_->listen("127.0.0.1", port_));
        ASSERT_TRUE(server_->start());
    }

    void TearDown() override {
        ipcClient_.reset();
        if (agent_) {
            agent_->shutdown();
            agent_.reset();
        }
        server_->stop();
        EventBuffer::instance().setRemoteSink(nullptr);
        EventBuffer::instance().clear();
        for (const char* name : {"XDG_RUNTIME_DIR", "TMPDIR"}) {
            if (hadEnv_[name]) {
                setenv(name, savedEnv_[name].c_str(), 1);
            } else {
                unsetenv(name);
            }
        }
        std::error_code ec;
        std::filesystem::remove_all(runtimeDir_, ec);
    }

    // Capability combination + loopback server address; with remote=false the
    // unreachable port is not configured, avoiding interference with assertions
    AgentConfig loopConfig(bool remote, bool standalone, bool ipc) {
        AgentConfig config;
        config.enableRemote = remote;
        config.enableLocalIpc = ipc;
        config.enableStandaloneScript = standalone;
        config.remoteClient.serverIp = "127.0.0.1";
        config.remoteClient.serverPort = port_;
        config.remoteClient.reconnectInterval = 1;
        config.remoteClient.maxReconnectInterval = 1;
        config.remoteClient.heartbeatInterval = 30;
        config.remoteClient.connectTimeout = 2;
        return config;
    }

    // Initialize + start; remote cases additionally run the registration
    // handshake (the server replies with a registration ack as soon as it
    // receives agent.register), while local-only cases only verify wiring and
    // the IPC surface
    bool startAgent(const AgentConfig& config, bool expectRegister) {
        agent_ = std::make_unique<Agent>();
        if (!agent_->initialize(config)) return false;
        if (!agent_->start()) return false;
        if (!expectRegister) return true;
        if (!waitForServerBodyType("agent.register", 1)) return false;
        ackAllRegisters();
        return waitRemoteState("connected");
    }

    bool waitRemoteState(const std::string& stateName,
                         std::chrono::milliseconds timeout = 3000ms) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            const auto* client = agent_ ? agent_->getRemoteClient() : nullptr;
            if (client && client->connectionStateName() == stateName) return true;
            std::this_thread::sleep_for(10ms);
        }
        return false;
    }

    bool waitForServerBodyType(const std::string& type, std::size_t count,
                               std::chrono::milliseconds timeout = 3000ms) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                std::size_t seen = 0;
                for (const auto& msg : serverMessages_) {
                    try {
                        if (json::parse(msg->body).value("type", "") == type) ++seen;
                    } catch (const std::exception&) {}
                }
                if (seen >= count) return true;
            }
            std::this_thread::sleep_for(10ms);
        }
        return false;
    }

    // Re-send registration acks for every unacked agent.register (same applies
    // when the handshake repeats after a client rebuild)
    void ackAllRegisters() {
        std::vector<MessagePtr> pending;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (std::size_t i = ackedRegisters_; i < serverMessages_.size(); ++i) {
                try {
                    if (json::parse(serverMessages_[i]->body).value("type", "") ==
                        "agent.register") {
                        pending.push_back(serverMessages_[i]);
                    }
                } catch (const std::exception&) {}
            }
            ackedRegisters_ = serverMessages_.size();
        }
        const json ack = {
            {"type", "agent.register_ack"},
            {"success", true},
            {"agentId", "srv-loop"},
        };
        for (std::size_t i = 0; i < pending.size(); ++i) {
            server_->send(server_->getSessionIds()[0],
                Message::create(MessageType::Notify, ack.dump()));
        }
    }

    // The Agent-assembled LocalIpcServer always lands on the redirected default
    // endpoint
    std::string ipcEndpoint() const { return (runtimeDir_ / "wingman.sock").string(); }

    // Send a remote command to the registered session and wait for the Response
    // with the same sequence number; returns the response body JSON
    json sendCommand(const std::string& type, const json& fields = json::object(),
                     std::chrono::milliseconds timeout = 5000ms) {
        json body = {{"type", type}};
        for (auto it = fields.begin(); it != fields.end(); ++it) {
            body[it.key()] = it.value();
        }
        auto request = Message::create(MessageType::Request, body.dump());
        const auto sequence = nextSequence_++;
        request->header.sequence = sequence;
        if (!server_->send(server_->getSessionIds()[0], request)) {
            return json(); // null
        }
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (const auto& msg : serverMessages_) {
                    if (msg->header.type == MessageType::Response &&
                        msg->header.sequence == sequence) {
                        try {
                            return json::parse(msg->body);
                        } catch (const std::exception&) {
                            return json();
                        }
                    }
                }
            }
            std::this_thread::sleep_for(10ms);
        }
        return json(); // timed out
    }

    // Issue a GUI request over local IPC, returning the response envelope
    // {type,id,data}
    std::optional<json> ipc(const std::string& method,
                            const json& params = json::object()) {
        const uint64_t id = ipcClient_->call(method, params.dump());
        EXPECT_NE(id, 0u);
        const auto message = ipcClient_->awaitResponse(id, std::chrono::seconds{5});
        if (!message) {
            return std::nullopt;
        }
        try {
            return json::parse(message->payload);
        } catch (const std::exception&) {
            return std::nullopt;
        }
    }

    int port_ = 0;
    std::unique_ptr<Agent> agent_;
    TcpServerPtr server_;
    std::unique_ptr<LoopbackIpcClient> ipcClient_;

    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<MessagePtr> serverMessages_;
    std::size_t ackedRegisters_ = 0;
    uint64_t nextSequence_ = 100;

    std::filesystem::path runtimeDir_;
    std::map<std::string, std::string> savedEnv_;
    std::map<std::string, bool> hadEnv_;
};

// ----- Local IPC surface assembled by Agent::start() (full GUI chain) -----

TEST_F(AgentLoopbackTest, LocalIpcServesVersionThroughAgentWiring) {
    ASSERT_TRUE(startAgent(loopConfig(false, true, true), false));
    ipcClient_ = std::make_unique<LoopbackIpcClient>(ipcEndpoint());
    ASSERT_TRUE(ipcClient_->connect());

    const auto response = ipc("system.getVersion");
    ASSERT_TRUE(response.has_value());
    EXPECT_EQ(response->at("type").get<std::string>(), "response");
    ASSERT_TRUE(response->at("data").at("success").get<bool>());
    EXPECT_EQ(response->at("data").at("result").at("server").get<std::string>(),
        "wingman");
}

TEST_F(AgentLoopbackTest, GetStatusProvidersReflectLocalOnlyAgent) {
    // LocalIpc-only agent: the providers injected by start() should faithfully
    // report "remote disabled, IPC client online, legacy mode Unknown"
    ASSERT_TRUE(startAgent(loopConfig(false, true, true), false));
    ipcClient_ = std::make_unique<LoopbackIpcClient>(ipcEndpoint());
    ASSERT_TRUE(ipcClient_->connect());

    const auto response = ipc("system.getStatus");
    ASSERT_TRUE(response.has_value());
    const auto& data = response->at("data");
    ASSERT_TRUE(data.at("success").get<bool>());
    const auto& result = data.at("result");
    // Config has StandaloneScript + LocalIpc (no remote) -> derived Standalone
    EXPECT_EQ(result.at("mode").get<int>(),
        static_cast<int>(RunMode::Standalone));
    EXPECT_FALSE(result.at("remoteConnected").get<bool>());
    EXPECT_EQ(result.at("remoteState").get<std::string>(), "disabled");
    EXPECT_TRUE(result.at("ipcClientConnected").get<bool>());
}

TEST_F(AgentLoopbackTest, ConfigGetRemoteMirrorsAgentConfig) {
    AgentConfig config = loopConfig(false, true, true);
    config.remoteClient.serverIp = "10.0.0.42";
    config.remoteClient.serverPort = 4123;
    config.remoteClient.registerToken = "seed-tok";
    ASSERT_TRUE(startAgent(config, false));
    ipcClient_ = std::make_unique<LoopbackIpcClient>(ipcEndpoint());
    ASSERT_TRUE(ipcClient_->connect());

    const auto response = ipc("config.getRemote");
    ASSERT_TRUE(response.has_value());
    const auto& data = response->at("data");
    ASSERT_TRUE(data.at("success").get<bool>());
    EXPECT_EQ(data.at("result").at("serverIp").get<std::string>(), "10.0.0.42");
    EXPECT_EQ(data.at("result").at("serverPort").get<int>(), 4123);
    EXPECT_EQ(data.at("result").at("registerToken").get<std::string>(), "seed-tok");
}

TEST_F(AgentLoopbackTest, ConfigSetRemoteValidationMatrixAndNoRemoteApply) {
    // Validation happens inside the lambda injected by start(), before
    // applyRemoteConfig: each invalid input is rejected in turn and the config is
    // left untouched; valid input falls into "remote outbound not enabled"
    ASSERT_TRUE(startAgent(loopConfig(false, true, true), false));
    ipcClient_ = std::make_unique<LoopbackIpcClient>(ipcEndpoint());
    ASSERT_TRUE(ipcClient_->connect());

    const std::vector<std::pair<json, std::string>> invalid{
        {json{{"serverIp", 123}}, "serverIp 必须为非空字符串"},  // i18n-keep: exact error string from agent.cpp
        {json{{"serverIp", ""}}, "serverIp 必须为非空字符串"},  // i18n-keep: exact error string from agent.cpp
        {json{{"serverPort", "9527"}}, "serverPort 必须为整数"},  // i18n-keep: exact error string from agent.cpp
        {json{{"serverPort", 0}}, "serverPort 超出范围 (1-65535)"},  // i18n-keep: exact error string from agent.cpp
        {json{{"serverPort", 70000}}, "serverPort 超出范围 (1-65535)"},  // i18n-keep: exact error string from agent.cpp
        {json{{"registerToken", 5}}, "registerToken 必须为字符串"},  // i18n-keep: exact error string from agent.cpp
        {json{{"registerToken", std::string(257, 'x')}}, "registerToken 过长（上限 256 字符）"},  // i18n-keep: exact error string from agent.cpp
    };
    for (const auto& [params, expected] : invalid) {
        const auto response = ipc("config.setRemote", params);
        ASSERT_TRUE(response.has_value()) << expected;
        EXPECT_FALSE(response->at("data").at("success").get<bool>()) << expected;
        EXPECT_EQ(response->at("data").at("error").get<std::string>(), expected);
    }

    // Validation passes but the agent has no remote-outbound capability: rejected
    // at the apply layer
    const auto valid = ipc("config.setRemote",
        json{{"serverIp", "10.1.1.1"}, {"serverPort", 4950}});
    ASSERT_TRUE(valid.has_value());
    EXPECT_FALSE(valid->at("data").at("success").get<bool>());
    EXPECT_EQ(valid->at("data").at("error").get<std::string>(),
        "远程出站未启用，无法应用远程配置");  // i18n-keep: exact error string from agent.cpp

    // The rejection path does not touch the config
    const auto after = ipc("config.getRemote");
    ASSERT_TRUE(after.has_value());
    EXPECT_EQ(after->at("data").at("result").at("serverIp").get<std::string>(),
        AgentConfig{}.remoteClient.serverIp);
}

TEST_F(AgentLoopbackTest, ConfigSetRemoteAppliesAndPersists) {
    // Real chain: GUI config.setRemote -> validation/apply lambda injected by
    // start() -> Agent::applyRemoteConfig hot-rebuilds the client -> writes back
    // to the config file
    const auto path = fs::path(tempPath("setremote"));
    AgentConfig seed = loopConfig(true, true, true);
    ASSERT_TRUE(seed.saveToFile(path.string()));

    agent_ = std::make_unique<Agent>();
    ASSERT_TRUE(agent_->initialize(path.string()));
    ASSERT_TRUE(agent_->start());
    ASSERT_TRUE(waitForServerBodyType("agent.register", 1));
    ackAllRegisters();
    ASSERT_TRUE(waitRemoteState("connected"));

    ipcClient_ = std::make_unique<LoopbackIpcClient>(ipcEndpoint());
    ASSERT_TRUE(ipcClient_->connect());

    // The new address points at the loopback fixture server (127.0.0.1:port_):
    // reconnect succeeds immediately after the rebuild. Beware unusable
    // unroutable IPs (e.g. fake 10.x addresses): the synchronous connect's SYN
    // retries block applyRemoteConfig for a long time and then wreck the IPC
    // response timing (observed in practice)
    const auto response = ipc("config.setRemote",
        json{{"serverIp", "127.0.0.1"}, {"serverPort", port_},
             {"registerToken", "tok-9"}});
    ASSERT_TRUE(response.has_value());
    const auto& data = response->at("data");
    ASSERT_TRUE(data.at("success").get<bool>()) << data.dump();
    EXPECT_EQ(data.at("result").at("serverIp").get<std::string>(), "127.0.0.1");
    EXPECT_EQ(data.at("result").at("serverPort").get<int>(), port_);
    EXPECT_EQ(data.at("result").at("registerToken").get<std::string>(), "tok-9");

    // Takes effect in memory + persisted to disk (survives a runtime restart)
    EXPECT_EQ(agent_->getConfig().remoteClient.serverPort, port_);
    const auto reloaded = AgentConfig::loadFromFile(path.string());
    EXPECT_EQ(reloaded.remoteClient.serverIp, "127.0.0.1");
    EXPECT_EQ(reloaded.remoteClient.serverPort, port_);
    EXPECT_EQ(reloaded.remoteClient.registerToken, "tok-9");
}

// agent.register should carry the device capability vocabulary (ADR: Capability
// System): platform=desktop + a capabilities list (aligned with the server side's
// KnownCapabilities, reporting only genuinely implemented capabilities); it must
// not over-report input.touch/screen.stream (not provided on desktop).
TEST_F(AgentLoopbackTest, RegisterReportsDesktopCapabilityVocabulary) {
    const auto path = fs::path(tempPath("caps"));
    AgentConfig seed = loopConfig(true, true, true);
    ASSERT_TRUE(seed.saveToFile(path.string()));

    agent_ = std::make_unique<Agent>();
    ASSERT_TRUE(agent_->initialize(path.string()));
    ASSERT_TRUE(agent_->start());
    ASSERT_TRUE(waitForServerBodyType("agent.register", 1));

    // Assert on the last agent.register body (reconnect scenarios register
    // multiple times; take the newest)
    json registerBody;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& msg : serverMessages_) {
            try {
                auto body = json::parse(msg->body);
                if (body.value("type", "") == "agent.register") {
                    registerBody = std::move(body);
                }
            } catch (const std::exception&) {}
        }
    }
    ASSERT_FALSE(registerBody.is_null()) << "no agent.register captured";
    EXPECT_EQ(registerBody.value("platform", ""), "desktop");

    ASSERT_TRUE(registerBody.contains("capabilities"));
    const auto caps = registerBody["capabilities"];
    ASSERT_TRUE(caps.is_array()) << caps.dump();
    ASSERT_FALSE(caps.empty()) << caps.dump();
    for (const char* expect : {"screen.capture", "input.mouse", "input.keyboard",
                               "window.enumerate", "window.activate", "process.spawn",
                               "vision.image", "vision.color", "ocr"}) {
        EXPECT_TRUE(std::find(caps.begin(), caps.end(), expect) != caps.end())
            << "missing capability: " << expect;
    }
    // No over-reporting: desktop has no touch/streaming capability
    EXPECT_TRUE(std::find(caps.begin(), caps.end(), "input.touch") == caps.end());
    EXPECT_TRUE(std::find(caps.begin(), caps.end(), "screen.stream") == caps.end());
    // Whether ml.onnx is declared matches this binary's build switch (default OFF
    // uses ml_stub)
#ifdef WINGMAN_ENABLE_ML
    EXPECT_TRUE(std::find(caps.begin(), caps.end(), "ml.onnx") != caps.end());
#else
    EXPECT_TRUE(std::find(caps.begin(), caps.end(), "ml.onnx") == caps.end());
#endif
}

TEST_F(AgentLoopbackTest, ConfigSetRemoteWithUnwritableConfigPathReportsPartialApply) {
    const auto dir = fs::path(tempPath("dir3"));
    const auto path = dir / "nested" / "config.toml";
    agent_ = std::make_unique<Agent>();
    // Unwritable config path: initialize lands the default config (remote pointing
    // at the default port 8888); applyRemoteConfig first re-points the remote at
    // the loopback server (hitting the same write-back failure leg), after start()
    // the remote is connectable, then the full IPC config.setRemote chain runs
    ASSERT_TRUE(agent_->initialize(path.string()));
    AgentConfig redirect;
    redirect.remoteClient.serverIp = "127.0.0.1";
    redirect.remoteClient.serverPort = port_;
    EXPECT_EQ(agent_->applyRemoteConfig(redirect.remoteClient),
        "配置已应用（本次运行生效），但写入配置文件失败");  // i18n-keep: exact error string from agent.cpp

    ASSERT_TRUE(agent_->start());
    ASSERT_TRUE(waitForServerBodyType("agent.register", 1));
    ackAllRegisters();
    ASSERT_TRUE(waitRemoteState("connected"));

    ipcClient_ = std::make_unique<LoopbackIpcClient>(ipcEndpoint());
    ASSERT_TRUE(ipcClient_->connect());

    const auto response = ipc("config.setRemote",
        json{{"serverIp", "127.0.0.1"}, {"serverPort", port_},
             {"registerToken", "tok-part"}});
    ASSERT_TRUE(response.has_value());
    const auto& data = response->at("data");
    // The new client reconnects to the reachable server successfully, but the
    // config-file write-back fails -> the partial-success error string
    EXPECT_FALSE(data.at("success").get<bool>()) << data.dump();
    EXPECT_EQ(data.at("error").get<std::string>(),
        "配置已应用（本次运行生效），但写入配置文件失败");  // i18n-keep: exact error string from agent.cpp
    EXPECT_EQ(agent_->getConfig().remoteClient.registerToken, "tok-part");
}

TEST_F(AgentLoopbackTest, EventBufferForwardsSelectedEventsToServer) {
    // EventBuffer -> remote sink filtered forwarding: the three types
    // trigger.fired/script.state_changed/script.output go out (agent.event),
    // log.line stays local
    ASSERT_TRUE(startAgent(loopConfig(true, true, false), true));

    EventBuffer::instance().push("trigger.fired", json{{"id", 7}});
    EventBuffer::instance().push("script.state_changed", json{{"id", "s1"}, {"state", "stopped"}});
    EventBuffer::instance().push("script.output", json{{"id", "s1"}, {"line", "hi"}});
    EventBuffer::instance().push("log.line", json{{"text", "local only"}});

    ASSERT_TRUE(waitForServerBodyType("agent.event", 3));

    std::vector<std::pair<std::string, json>> forwarded;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& msg : serverMessages_) {
            if (msg->header.type != MessageType::Notify) continue;
            const auto body = json::parse(msg->body);
            if (body.value("type", "") != "agent.event") continue;
            forwarded.emplace_back(body.at("event").get<std::string>(),
                body.at("data"));
        }
    }
    ASSERT_EQ(forwarded.size(), 3u);
    std::sort(forwarded.begin(), forwarded.end(),
        [](const auto& a, const auto& b) { return a.first < b.first; });
    EXPECT_EQ(forwarded[0].first, "script_output");
    EXPECT_EQ(forwarded[0].second.at("line"), "hi");
    EXPECT_EQ(forwarded[1].first, "script_state");
    EXPECT_EQ(forwarded[1].second.at("state"), "stopped");
    EXPECT_EQ(forwarded[2].first, "trigger_fired");
    EXPECT_EQ(forwarded[2].second.at("id"), 7);
}

TEST_F(AgentLoopbackTest, ShutdownClearsRemoteEventSink) {
    // Defect regression pin: shutdown must detach the EventBuffer remote sink
    // (the lambda captures `this`). Regression scenario: after the Agent is
    // destroyed the process-level singleton still holds a dangling callback and
    // any later push is UB. Assertion: a push after shutdown neither crashes nor
    // produces an agent.event.
    ASSERT_TRUE(startAgent(loopConfig(true, true, false), true));
    agent_->shutdown();
    agent_.reset();

    EventBuffer::instance().push("trigger.fired", json{{"id", 8}});
    std::this_thread::sleep_for(300ms);

    std::size_t events = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& msg : serverMessages_) {
            try {
                if (json::parse(msg->body).value("type", "") == "agent.event") ++events;
            } catch (const std::exception&) {}
        }
    }
    EXPECT_EQ(events, 0u);
}

// ----- Remote command surface (Go server -> agent over agentcore protocol) -----

TEST_F(AgentLoopbackTest, GetStatusReportsScriptsAndLinkState) {
    ASSERT_TRUE(startAgent(loopConfig(true, true, false), true));

    // Preseed a loaded (not started) script: get_status should list it. Real
    // contract: after loading, the state asynchronously settles to stopped
    // (loaded is only a transient state, so the first query may still see
    // loaded); poll until the settled value, then pin the envelope fields
    const auto scriptPath = writeScriptFile("loaded.lua", "return 1\n");
    const auto scriptId = agent_->getStandaloneMode()->loadScript(scriptPath);
    ASSERT_FALSE(scriptId.empty());

    json status;
    bool settled = false;
    for (int i = 0; i < 60 && !settled; ++i) {
        const auto body = sendCommand("get_status");
        ASSERT_TRUE(body.is_object()) << "timed out waiting for get_status response";
        ASSERT_TRUE(body.at("success").get<bool>()) << body.dump();
        status = body.at("data");
        const auto& scripts = status.at("scripts");
        if (!scripts.empty() && scripts[0].at("state") == "stopped") {
            settled = true;
        } else {
            std::this_thread::sleep_for(50ms);
        }
    }
    ASSERT_TRUE(settled) << status.dump();
    EXPECT_EQ(status.at("mode").get<int>(),
        static_cast<int>(agent_->getMode()));
    EXPECT_TRUE(status.at("remoteConnected").get<bool>());
    EXPECT_EQ(status.at("remoteState").get<std::string>(), "connected");
    EXPECT_TRUE(status.at("standaloneRunning").get<bool>());
    ASSERT_EQ(status.at("scripts").size(), 1u);
    EXPECT_EQ(status.at("scripts")[0].at("id"), scriptId);
    EXPECT_EQ(status.at("scripts")[0].at("path"), scriptPath);
    EXPECT_EQ(status.at("scripts")[0].at("state"), "stopped");
}

TEST_F(AgentLoopbackTest, GetStatusReportsErroredScript) {
    // Syntactically invalid script: startScript fails compilation synchronously
    // -> run_script returns an error envelope directly ("failed to start script"),
    // and the script is listed in get_status with state error
    ASSERT_TRUE(startAgent(loopConfig(true, true, false), true));
    const auto badPath = writeScriptFile("bad.lua", "this is not lua )(\n");

    const auto started = sendCommand("run_script", json{{"path", badPath}});
    ASSERT_TRUE(started.is_object()) << "timed out";
    ASSERT_FALSE(started.at("success").get<bool>()) << started.dump();
    EXPECT_EQ(started.at("error").get<std::string>().rfind("failed to start script: ", 0), 0);

    for (int i = 0; i < 100; ++i) {
        const auto body = sendCommand("get_status");
        ASSERT_TRUE(body.is_object()) << "timed out";
        ASSERT_TRUE(body.at("success").get<bool>()) << body.dump();
        const auto& scripts = body.at("data").at("scripts");
        if (!scripts.empty() && scripts[0].at("state") == "error") {
            EXPECT_FALSE(scripts[0].at("error").get<std::string>().empty());
            return;
        }
        std::this_thread::sleep_for(50ms);
    }
    FAIL() << "script did not reach error state within timeout";
}

TEST_F(AgentLoopbackTest, ListWindowsReturnsArrayEnvelope) {
    ASSERT_TRUE(startAgent(loopConfig(true, true, false), true));

    const auto body = sendCommand("list_windows");
    ASSERT_TRUE(body.is_object()) << "timed out waiting for list_windows response";
    ASSERT_TRUE(body.at("success").get<bool>()) << body.dump();
    ASSERT_TRUE(body.at("data").is_array());
    // Window counts vary by desktop environment; pin the envelope contract
    // element by element
    for (const auto& window : body.at("data")) {
        EXPECT_TRUE(window.contains("handle"));
        EXPECT_TRUE(window.contains("title"));
        EXPECT_TRUE(window.at("bounds").contains("width"));
    }
}

TEST_F(AgentLoopbackTest, RemoteOnlyAgentCommandLegs) {
    // Agent with no StandaloneMode: the two "unavailable" legs for run_script /
    // stop_script, plus get_status with empty scripts
    ASSERT_TRUE(startAgent(loopConfig(true, false, false), true));

    auto body = sendCommand("run_script", json{{"path", "/tmp/whatever.lua"}});
    ASSERT_TRUE(body.is_object()) << "timed out";
    EXPECT_FALSE(body.at("success").get<bool>());
    EXPECT_EQ(body.at("error"), "StandaloneMode not available");

    body = sendCommand("stop_script", json{{"script_id", "s1"}});
    ASSERT_TRUE(body.is_object()) << "timed out";
    EXPECT_FALSE(body.at("success").get<bool>());
    EXPECT_EQ(body.at("error"), "StandaloneMode not available");

    body = sendCommand("get_status");
    ASSERT_TRUE(body.is_object()) << "timed out";
    ASSERT_TRUE(body.at("success").get<bool>());
    EXPECT_TRUE(body.at("data").at("scripts").empty());
    EXPECT_FALSE(body.at("data").at("standaloneRunning").get<bool>());
}

TEST_F(AgentLoopbackTest, RunScriptParameterLegs) {
    ASSERT_TRUE(startAgent(loopConfig(true, true, false), true));

    // Missing path parameter
    auto body = sendCommand("run_script");
    ASSERT_TRUE(body.is_object()) << "timed out";
    EXPECT_FALSE(body.at("success").get<bool>());
    EXPECT_EQ(body.at("error"), "missing path parameter");

    // An empty path is rejected too
    body = sendCommand("run_script", json{{"path", ""}});
    ASSERT_TRUE(body.is_object()) << "timed out";
    EXPECT_EQ(body.at("error"), "missing path parameter");

    // Non-existent file: load fails
    const auto missing = (fs::path(tempPath("missing")) += ".lua").string();
    body = sendCommand("run_script", json{{"path", missing}});
    ASSERT_TRUE(body.is_object()) << "timed out";
    EXPECT_FALSE(body.at("success").get<bool>());
    EXPECT_EQ(body.at("error"), "failed to load script: " + missing);

    // Valid file: accepted and started
    const auto good = writeScriptFile("good.lua", "return 42\n");
    body = sendCommand("run_script", json{{"path", good}});
    ASSERT_TRUE(body.is_object()) << "timed out";
    ASSERT_TRUE(body.at("success").get<bool>()) << body.dump();
    EXPECT_EQ(body.at("message").get<std::string>().rfind("script started: ", 0), 0);
}

TEST_F(AgentLoopbackTest, StopScriptErrorLegs) {
    ASSERT_TRUE(startAgent(loopConfig(true, true, false), true));

    // Missing script_id
    auto body = sendCommand("stop_script");
    ASSERT_TRUE(body.is_object()) << "timed out";
    EXPECT_FALSE(body.at("success").get<bool>());
    EXPECT_EQ(body.at("error"), "missing script_id parameter");

    // Unknown id (script exists but was never run -> cooperative stop returns
    // failure, so this error leg is deterministic)
    const auto scriptPath = writeScriptFile("idle.lua", "return 9\n");
    const auto scriptId = agent_->getStandaloneMode()->loadScript(scriptPath);
    ASSERT_FALSE(scriptId.empty());
    body = sendCommand("stop_script", json{{"script_id", scriptId}});
    ASSERT_TRUE(body.is_object()) << "timed out";
    EXPECT_FALSE(body.at("success").get<bool>());
    EXPECT_EQ(body.at("error"), "failed to stop script: " + scriptId);

    body = sendCommand("stop_script", json{{"script_id", "script_404"}});
    ASSERT_TRUE(body.is_object()) << "timed out";
    EXPECT_EQ(body.at("error"), "failed to stop script: script_404");
}

TEST_F(AgentLoopbackTest, UnknownRemoteCommandFails) {
    ASSERT_TRUE(startAgent(loopConfig(true, true, false), true));

    const auto body = sendCommand("no.such.command");
    ASSERT_TRUE(body.is_object()) << "timed out waiting for response";
    EXPECT_FALSE(body.at("success").get<bool>());
    EXPECT_EQ(body.at("error"), "unknown command: no.such.command");
}

TEST_F(AgentLoopbackTest, TriggerCommandsReuseRpcDispatcher) {
    // Dispatcher reuse: remote trigger.* and local IPC share the handler.
    // CommandData string values are parsed as JSON (a config object string ->
    // object parameters), non-JSON values are passed through verbatim (plain
    // string names), and handler error envelopes are relayed back remotely.
    ASSERT_TRUE(startAgent(loopConfig(true, true, false), true));

    // config is sent as a JSON string -> dispatchViaRpcDispatcher parses it
    // back into an object
    auto body = sendCommand("trigger.add",
        json{{"config", R"({"name":"from-json","interval":250})"}});
    ASSERT_TRUE(body.is_object()) << "timed out";
    ASSERT_TRUE(body.at("success").get<bool>()) << body.dump();
    ASSERT_TRUE(body.at("data").contains("id"));

    // Non-JSON value falls back to a string parameter
    body = sendCommand("trigger.add", json{{"name", "plain-name"}});
    ASSERT_TRUE(body.is_object()) << "timed out";
    ASSERT_TRUE(body.at("success").get<bool>()) << body.dump();

    body = sendCommand("trigger.list");
    ASSERT_TRUE(body.is_object()) << "timed out";
    ASSERT_TRUE(body.at("success").get<bool>());
    const auto& triggers = body.at("data").at("triggers");
    ASSERT_TRUE(triggers.is_array());
    std::vector<std::string> names;
    for (const auto& trigger : triggers) {
        names.push_back(trigger.at("name").get<std::string>());
    }
    EXPECT_NE(std::find(names.begin(), names.end(), "from-json"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "plain-name"), names.end());

    // Handler error envelope -> success=false + error relayed verbatim
    // (branches 71-73). With no id field: CommandData lacks id -> handler falls
    // back to the default "0" -> non-existent trigger. (A numeric-string id
    // would be parsed into a number by dispatchViaRpcDispatcher, and the
    // handler's value("id","0") string read would throw type_error — that's a
    // different dispatcher-catch leg, semantically equivalent but not pinned
    // here.)
    body = sendCommand("trigger.update");
    ASSERT_TRUE(body.is_object()) << "timed out";
    EXPECT_FALSE(body.at("success").get<bool>());
    EXPECT_EQ(body.at("error"), "Trigger not found");
}

TEST_F(AgentLoopbackTest, ScreenshotCaptureReusesRpcDispatcherEnvelope) {
    // screenshot.capture reuses the handler via dispatchViaRpcDispatcher.
    // Capture success depends on the environment (VISION available / a usable
    // screen), so only the envelope contract is pinned: a `success` boolean must
    // be present. This envelope has success but no result -> it takes the
    // okData(payload.dump()) fallback leg (line 79)
    ASSERT_TRUE(startAgent(loopConfig(true, true, false), true));

    const auto body = sendCommand("screenshot.capture");
    ASSERT_TRUE(body.is_object()) << "timed out waiting for screenshot response";
    EXPECT_TRUE(body.at("success").is_boolean()) << body.dump();
}

TEST_F(AgentLoopbackTest, SystemShutdownCommandStopsAgent) {
    // Defect regression pin: system.shutdown once ran stop() synchronously on
    // the command callback thread -> self-deadlock against the RemoteClient
    // message-handling thread (EDEADLK), so the ack could never be sent. Current
    // contract: ack first, with stop completed asynchronously on a dedicated
    // thread
    ASSERT_TRUE(startAgent(loopConfig(true, true, false), true));

    const auto body = sendCommand("system.shutdown");
    ASSERT_TRUE(body.is_object()) << "timed out waiting for shutdown response";
    ASSERT_TRUE(body.at("success").get<bool>()) << body.dump();
    EXPECT_EQ(body.at("message"), "agent shutting down");

    // Asynchronous stop: poll until every component has fully stopped (stop()
    // clears running_ first, then stops components one by one; waiting on
    // isRunning alone is not enough to confirm teardown finished — TearDown
    // would race with the background thread)
    const auto deadline = std::chrono::steady_clock::now() + 3000ms;
    while (std::chrono::steady_clock::now() < deadline) {
        if (!agent_->isRunning() &&
            !agent_->getRemoteClient()->isRunning() &&
            !agent_->getStandaloneMode()->isRunning()) {
            break;
        }
        std::this_thread::sleep_for(10ms);
    }
    EXPECT_FALSE(agent_->isRunning());
    EXPECT_FALSE(agent_->getRemoteClient()->isRunning());
    EXPECT_FALSE(agent_->getStandaloneMode()->isRunning());
    std::this_thread::sleep_for(200ms); // teardown margin: let the background stop thread exit before TearDown
}

#endif // !_WIN32
