#include <gtest/gtest.h>

#include "wingman/runtime/cli.hpp"
#include "wingman/runtime/commands/build_command.hpp"
#include "wingman/runtime/commands/script_command.hpp"
#include "wingman/runtime/commands/stop_command.hpp"
#include "wingman/runtime/config.hpp"
#include "wingman/runtime/packer.hpp"
#include "wingman/runtime/resource_loader.hpp"
#include "wingman/runtime/runtime_context.hpp"
#include "wingman/lua/lua_script_engine.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <chrono>

namespace wingman::runtime::commands {
extern std::string g_lastStartConfigPath;
extern bool g_lastStartForceStandalone;
}

namespace {

class WorkingDirectoryGuard {
public:
    explicit WorkingDirectoryGuard(const std::filesystem::path& path)
        : original_(std::filesystem::current_path()) {
        std::filesystem::current_path(path);
    }

    ~WorkingDirectoryGuard() {
        std::filesystem::current_path(original_);
    }

private:
    std::filesystem::path original_;
};

std::filesystem::path makeTempDir() {
    const auto path = std::filesystem::temp_directory_path() /
        ("wingman-agent-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(path);
    return path;
}

} // namespace

TEST(RuntimeCliTest, HelpCommandReturnsSuccess) {
    EXPECT_EQ(wingman::runtime::dispatchCommand({"help"}), 0);
}

// One-click installer verifies installation via wingman-agent --version (three equivalent spellings)
TEST(RuntimeCliTest, VersionCommandReturnsSuccess) {
    EXPECT_EQ(wingman::runtime::dispatchCommand({"--version"}), 0);
    EXPECT_EQ(wingman::runtime::dispatchCommand({"-V"}), 0);
    EXPECT_EQ(wingman::runtime::dispatchCommand({"version"}), 0);
}

TEST(RuntimeCliTest, EmptyArgsReturnFailure) {
    EXPECT_EQ(wingman::runtime::dispatchCommand({}), 1);
}

TEST(RuntimeCliTest, UnknownCommandReturnsFailure) {
    EXPECT_EQ(wingman::runtime::dispatchCommand({"unknown"}), 1);
}

TEST(RuntimeCliTest, StartDispatchUsesDefaultConfig) {
    wingman::runtime::commands::g_lastStartConfigPath.clear();
    EXPECT_EQ(wingman::runtime::dispatchCommand({"start"}), 42);
    EXPECT_EQ(wingman::runtime::commands::g_lastStartConfigPath, "agent.toml");
}

TEST(RuntimeCliTest, StartDispatchUsesExplicitConfig) {
    wingman::runtime::commands::g_lastStartConfigPath.clear();
    EXPECT_EQ(wingman::runtime::dispatchCommand({"start", "--config", "custom.toml"}), 42);
    EXPECT_EQ(wingman::runtime::commands::g_lastStartConfigPath, "custom.toml");
}

TEST(RuntimeCliTest, StartDispatchUsesStandaloneFlag) {
    wingman::runtime::commands::g_lastStartForceStandalone = false;
    EXPECT_EQ(wingman::runtime::dispatchCommand({"start", "--standalone"}), 42);
    EXPECT_TRUE(wingman::runtime::commands::g_lastStartForceStandalone);
}

TEST(RuntimeCliTest, StartDispatchRejectsUnknownOption) {
    EXPECT_EQ(wingman::runtime::dispatchCommand({"start", "--bad"}), 1);
}

TEST(RuntimeCliTest, StopDispatchRejectsArguments) {
    EXPECT_EQ(wingman::runtime::dispatchCommand({"stop", "extra"}), 1);
}

TEST(RuntimeCliTest, StatusDispatchRejectsArguments) {
    EXPECT_EQ(wingman::runtime::dispatchCommand({"status", "extra"}), 1);
}

TEST(RuntimeCliTest, ScriptDispatchRequiresPath) {
    EXPECT_EQ(wingman::runtime::dispatchCommand({"script"}), 1);
}

TEST(RuntimeCliTest, BuildDispatchRequiresMandatoryFlags) {
    EXPECT_EQ(wingman::runtime::dispatchCommand({"build"}), 1);
}

TEST(RuntimeCliTest, BuildDispatchRejectsUnknownOption) {
    EXPECT_EQ(wingman::runtime::dispatchCommand({"build", "--bad"}), 1);
}

TEST(RuntimeCommandTest, ScriptCommandFailsWhenFileIsMissing) {
    EXPECT_EQ(wingman::runtime::commands::scriptCommand("/definitely/missing.lua", {}), 1);
}

// ========== script command execution (success / runtime error / uncompilable) ==========
// Existing tests only covered the missing-file leg; the command body (engine wiring, loadScript,
// runScript, unload teardown) was untested. The Lua engine is lazily registered via registerLuaEngine(),
// wired the same way as rpc_ipc_test.

namespace {

std::filesystem::path writeTempScript(const std::string& name, const std::string& content) {
    const auto dir = makeTempDir();
    const auto path = dir / name;
    std::ofstream file(path);
    file << content;
    return path;
}

// Redirect std::cout to an in-memory stream: scriptCommand pipes script print to std::cout,
// so the assertions confirm output reaches the terminal instead of being silently discarded by ScriptManager.
class ScopedCoutRedirect {
public:
    ScopedCoutRedirect()
        : original_(std::cout.rdbuf(captured_.rdbuf())) {}

    ~ScopedCoutRedirect() {
        std::cout.rdbuf(original_);
    }

    std::string captured() const { return captured_.str(); }

private:
    std::ostringstream captured_;
    std::streambuf* original_;
};

} // namespace

TEST(RuntimeCommandTest, ScriptCommandRunsLuaScriptToCompletion) {
    wingman::lua::registerLuaEngine();
    const auto script = writeTempScript("cli_ok.lua", "print('cli-ok')\n");
    EXPECT_EQ(wingman::runtime::commands::scriptCommand(script.string(), {}), 0);
}

TEST(RuntimeCommandTest, ScriptCommandPrintsScriptOutputToTerminal) {
    // CLI execution path has no EventBuffer: without an output callback, print is silently discarded
    wingman::lua::registerLuaEngine();
    const auto script = writeTempScript("cli_print.lua", "print('cli-stdout')\n");

    ScopedCoutRedirect redirect;
    EXPECT_EQ(wingman::runtime::commands::scriptCommand(script.string(), {}), 0);
    EXPECT_NE(redirect.captured().find("cli-stdout"), std::string::npos);
}

TEST(RuntimeCommandTest, ScriptCommandPassesArgumentsAsScriptEnv) {
    // Positional args go into config.env["arg1"..] (read by the script via env; here we only pin that
    // executing with args does not break the success path - env reads belong to the script engine, not this command)
    wingman::lua::registerLuaEngine();
    const auto script = writeTempScript("cli_args.lua", "print('cli-args')\n");
    EXPECT_EQ(wingman::runtime::commands::scriptCommand(script.string(), {"alpha", "beta"}), 0);
}

TEST(RuntimeCommandTest, ScriptCommandRejectsUnreadableScriptSource) {
    // A path that exists but cannot load as a script (a directory): exists passes, loadScript fails -
    // unlike a syntax error (the engine defers compilation to run, so syntax errors take the runScript failure leg)
    wingman::lua::registerLuaEngine();
    const auto dir = makeTempDir();
    EXPECT_EQ(wingman::runtime::commands::scriptCommand(dir.string(), {}), 1);
}

TEST(RuntimeCommandTest, ScriptCommandReportsRuntimeError) {
    wingman::lua::registerLuaEngine();
    const auto script = writeTempScript("cli_error.lua", "error('boom-from-cli')\n");
    EXPECT_EQ(wingman::runtime::commands::scriptCommand(script.string(), {}), 1);
}

TEST(RuntimeCommandTest, ScriptCommandRejectsUncompilableScript) {
    wingman::lua::registerLuaEngine();
    // Syntax errors fail at loadScript (runScript should not be reached)
    const auto script = writeTempScript("cli_syntax.lua", "local local\n");
    EXPECT_EQ(wingman::runtime::commands::scriptCommand(script.string(), {}), 1);
}

TEST(RuntimeCommandTest, BuildCommandFailsWhenScriptIsMissing) {
    wingman::runtime::commands::BuildOptions options;
    options.scriptPath = "/definitely/missing.lua";
    options.outputPath = "out.bin";
    EXPECT_EQ(wingman::runtime::commands::buildCommand(options), 1);
}

TEST(RuntimeCommandTest, BuildCommandFailsWhenRuntimeStubIsMissing) {
    const auto tempDir = makeTempDir();
    WorkingDirectoryGuard guard(tempDir);

    const auto scriptPath = tempDir / "test.lua";
    std::ofstream script(scriptPath);
    script << "print('ok')";
    script.close();

    wingman::runtime::commands::BuildOptions options;
    options.scriptPath = scriptPath.string();
    options.outputPath = (tempDir / "out.bin").string();

    EXPECT_EQ(wingman::runtime::commands::buildCommand(options), 1);
}

TEST(RuntimeCommandTest, BuildCommandWithStubFailsGracefullyOnNonPEHost) {
    // resolveStubPath only requires the candidate path to exist ("wingman-agent" preferred in CWD);
    // once a stub is found the full packing pipeline runs: on Linux resource embedding is unsupported (ELF container
    // not implemented), so build() fails gracefully with "Build failed" and exit code 1 (no exception).
    // Existing tests only covered the preconditions of missing script and missing stub.
    const auto tempDir = makeTempDir();
    WorkingDirectoryGuard guard(tempDir);

    const auto scriptPath = tempDir / "test.lua";
    std::ofstream script(scriptPath);
    script << "print('ok')";
    script.close();

    std::ofstream stub(tempDir / "wingman-agent", std::ios::binary);
    stub << "ELF-placeholder";
    stub.close();

    wingman::runtime::commands::BuildOptions options;
    options.scriptPath = scriptPath.string();
    options.outputPath = (tempDir / "out" / "app.bin").string();  // with parent dir -> exercises create_directories
    options.iconPath = (tempDir / "icon.ico").string();          // non-empty -> icon log line

    EXPECT_EQ(wingman::runtime::commands::buildCommand(options), 1);
}

TEST(RuntimeCommandTest, BuildOptionsDefaultToUnencryptedResources) {
    wingman::runtime::commands::BuildOptions commandOptions;
    wingman::runtime::PackerOptions packerOptions;

    EXPECT_FALSE(commandOptions.encrypt);
    EXPECT_FALSE(packerOptions.encrypt);
    // No password by default - encryption is explicit, and packing without a password is rejected
    EXPECT_TRUE(commandOptions.password.empty());
    EXPECT_TRUE(packerOptions.password.empty());
}

// Encrypted resources used to be rejected outright by Packer::build() ("loader does not support them yet").
// The loader now supports password-derived keys, so that behavior is obsolete: the two cases below are updated to
// "accept with password, hard-reject without one"; byte-level round-trip and wrong-password cases are in resource_pack_test.cpp.

TEST(RuntimeCommandTest, PackerRejectsEncryptionWithoutPassword) {
    const auto tempDir = makeTempDir();
    const auto scriptPath = tempDir / "test.lua";
    const auto stubPath = tempDir / "stub.bin";
    const auto outputPath = tempDir / "out.bin";

    {
        std::ofstream script(scriptPath);
        script << "print('ok')";
    }
    {
        std::ofstream stub(stubPath, std::ios::binary);
        stub << "stub";
    }

    wingman::runtime::PackerOptions options;
    options.scriptPath = scriptPath.string();
    options.stubPath = stubPath.string();
    options.outputPath = outputPath.string();
    options.encrypt = true;
    options.password.clear();

    wingman::runtime::Packer packer(options);
    const auto result = packer.build();

    // An encrypted pack without a password can never be opened, so rejection must happen before copying the stub
    EXPECT_FALSE(result.success);
    EXPECT_NE(result.message.find("requires a password"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(outputPath));
}

TEST(RuntimeCommandTest, PackerAcceptsEncryptedResourcesWhenGivenAPassword) {
    const auto tempDir = makeTempDir();
    const auto scriptPath = tempDir / "test.lua";
    const auto stubPath = tempDir / "stub.bin";
    const auto outputPath = tempDir / "out.bin";

    {
        std::ofstream script(scriptPath);
        script << "print('ok')";
    }
    {
        std::ofstream stub(stubPath, std::ios::binary);
        stub << "stub";
    }

    wingman::runtime::PackerOptions options;
    options.scriptPath = scriptPath.string();
    options.stubPath = stubPath.string();
    options.outputPath = outputPath.string();
    options.encrypt = true;
    options.password = "hunter2";

    wingman::runtime::Packer packer(options);
    const auto result = packer.build();

    // Encryption is no longer a rejection reason: the only remaining platform boundary is PE resource writing itself
    // (no counterpart to BeginUpdateResource/UpdateResource), the same boundary as the unencrypted case.
#ifdef _WIN32
    EXPECT_TRUE(result.success);
    EXPECT_TRUE(std::filesystem::exists(outputPath));
#else
    EXPECT_FALSE(result.success);
    EXPECT_EQ(result.message, "Failed to embed script resource");
    EXPECT_FALSE(std::filesystem::exists(outputPath));
#endif
}

TEST(RuntimeCommandTest, PackerRemovesPartialOutputWhenResourceEmbeddingFails) {
    const auto tempDir = makeTempDir();
    const auto scriptPath = tempDir / "test.lua";
    const auto stubPath = tempDir / "stub.bin";
    const auto outputPath = tempDir / "out.bin";

    {
        std::ofstream script(scriptPath);
        script << "print('ok')";
    }
    {
        std::ofstream stub(stubPath, std::ios::binary);
        stub << "stub";
    }

    wingman::runtime::PackerOptions options;
    options.scriptPath = scriptPath.string();
    options.stubPath = stubPath.string();
    options.outputPath = outputPath.string();
    options.encrypt = false;

    wingman::runtime::Packer packer(options);
    const auto result = packer.build();

#ifdef _WIN32
    EXPECT_TRUE(result.success);
    EXPECT_TRUE(std::filesystem::exists(outputPath));
#else
    EXPECT_FALSE(result.success);
    EXPECT_EQ(result.message, "Failed to embed script resource");
    EXPECT_FALSE(std::filesystem::exists(outputPath));
#endif
}

TEST(RuntimeCommandTest, StopCommandReturnsSuccessEvenWhenNoProcessFound) {
    EXPECT_EQ(wingman::runtime::commands::stopCommand(), 0);
}

TEST(RuntimeCommandTest, StatusCommandReturnsKnownExitCode) {
    const int code = wingman::runtime::commands::statusCommand();
    EXPECT_TRUE(code == 0 || code == 1);
}

TEST(RuntimeConfigTest, ParsesQuotedStringsAndInlineComments) {
    const auto config = wingman::runtime::AgentConfig::loadFromString(R"(
        enable_remote = true # connect to orchestrator
        [remote]
        server_ip = "10.0.0.5"
        server_port = 9527
        [standalone]
        script_dir = "scripts/local # not a comment"
    )");

    EXPECT_TRUE(config.enableRemote);
    EXPECT_EQ(config.remoteClient.serverIp, "10.0.0.5");
    EXPECT_EQ(config.remoteClient.serverPort, 9527);
    EXPECT_EQ(config.standalone.scriptDir, "scripts/local # not a comment");
}

// ========== ResourceLoader: Lua bytecode detection ==========

TEST(ResourceLoaderTest, LooksLikeLuaBytecodeDetectsLua54Chunk) {
    // Lua 5.4 undump signature: ESC 'L' 'u' 'a' + version byte 0x54 + format version 0x00
    const std::vector<uint8_t> data = {0x1B, 'L', 'u', 'a', 0x54, 0x00, 0x19, 0x93};
    EXPECT_TRUE(wingman::runtime::ResourceLoader::looksLikeLuaBytecode(data));
}

TEST(ResourceLoaderTest, LooksLikeLuaBytecodeDetectsLuaJitChunk) {
    const std::vector<uint8_t> data = {0x1B, 'L', 'J', 0x01, 0x04, 0x08};
    EXPECT_TRUE(wingman::runtime::ResourceLoader::looksLikeLuaBytecode(data));
}

TEST(ResourceLoaderTest, LooksLikeLuaBytecodeDetectsOlderLuaVersions) {
    // Lua 5.1/5.2/5.3 have different version bytes but share the same prefix signature
    for (const uint8_t version : {0x51, 0x52, 0x53}) {
        const std::vector<uint8_t> data = {0x1B, 'L', 'u', 'a', version};
        EXPECT_TRUE(wingman::runtime::ResourceLoader::looksLikeLuaBytecode(data));
    }
}

TEST(ResourceLoaderTest, LooksLikeLuaBytecodeRejectsPlainTextSource) {
    const std::string source = "print('ok')";
    const std::vector<uint8_t> data(source.begin(), source.end());
    EXPECT_FALSE(wingman::runtime::ResourceLoader::looksLikeLuaBytecode(data));
}

TEST(ResourceLoaderTest, LooksLikeLuaBytecodeRejectsShortAndEmptyPayloads) {
    EXPECT_FALSE(wingman::runtime::ResourceLoader::looksLikeLuaBytecode({}));
    EXPECT_FALSE(wingman::runtime::ResourceLoader::looksLikeLuaBytecode({0x1B}));
    EXPECT_FALSE(wingman::runtime::ResourceLoader::looksLikeLuaBytecode({0x1B, 'L'}));
    EXPECT_FALSE(wingman::runtime::ResourceLoader::looksLikeLuaBytecode({0x1B, 'L', 'u'}));
    EXPECT_FALSE(wingman::runtime::ResourceLoader::looksLikeLuaBytecode({0x1B, 'L', 'J'}));
}

TEST(ResourceLoaderTest, LooksLikeLuaBytecodeRejectsLuaWithoutEscape) {
    // Plain text containing "Lua" but missing the ESC prefix
    const std::vector<uint8_t> data = {'L', 'u', 'a', 0x54};
    EXPECT_FALSE(wingman::runtime::ResourceLoader::looksLikeLuaBytecode(data));
}
