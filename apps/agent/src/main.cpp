#include "wingman/runtime/cli.hpp"
#include "wingman/runtime/crash_setup.hpp"
#include "wingman/runtime/event_log_sink.hpp"
#include "wingman/runtime/resource_loader.hpp"
#include "wingman/runtime/commands/start_command.hpp"
#include "wingman/script/module_registry.hpp"
#include "wingman/script/script_engine_factory.hpp"
#ifdef WINGMAN_HAS_LUA
#include "wingman/lua/lua_script_engine.hpp"
#endif
#ifdef WINGMAN_ENABLE_PYTHON
#include "wingman/python/python_script_engine.hpp"
#endif
#include "wingman/version.hpp"
#include <cstdlib>  // std::getenv (included explicitly; do not rely on transitive includes)
#include <memory>
#include <string>
#include <vector>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>

namespace {

bool runEmbeddedScript() {
    wingman::runtime::ResourceLoader loader;

    if (!loader.hasEmbeddedScript()) {
        spdlog::debug("No embedded script found");
        return false;
    }

    spdlog::info("=== Embedded Script Detected ===");

    // The password for encrypted resources comes only from the environment: command-line
    // arguments land in shell history and process listings, while the whole point of
    // such artifacts is that the script source never touches disk. Whether a resource is
    // encrypted is known only when the loader parses the header; failures go to the callback.
    std::string password;
    if (const char* envPassword = std::getenv("WINGMAN_SCRIPT_PASSWORD")) {
        password = envPassword;
    }

    loader.setErrorCallback([](const std::string& message) {
        spdlog::error("Embedded script load failed: {}", message);
    });

    auto loadedScript = loader.loadScript(password);
    if (!loadedScript) {
        return false;
    }

    // Header fields enter ResourceInfo only after the header is parsed, so read this
    // metadata after a successful load.
    wingman::runtime::ResourceInfo info = loader.getResourceInfo();
    spdlog::info("Version: {}{}{}", info.version,
                 info.encrypted ? " (encrypted)" : "",
                 info.compressed ? " (compressed)" : "");
    spdlog::info("Original Size: {} bytes", info.originalSize);
    spdlog::info("Stored Size: {} bytes", info.compressedSize);

    spdlog::info("Script loaded: {} bytes{}", loadedScript->data.size(),
                 loadedScript->isBytecode ? " (Lua bytecode)" : "");

    try {
#ifdef WINGMAN_HAS_LUA
        auto engine = wingman::script::ScriptEngineFactory::instance().createEngine("lua");
        if (!engine) {
            spdlog::error("Lua script engine is not registered");
            return true;
        }

        if (!engine->initialize()) {
            spdlog::error("Failed to initialize Lua engine: {}", engine->getLastError());
            return true;
        }

        wingman::script::modules::registerAllModules(*engine);
        engine->setGlobal("_EMBEDDED", wingman::script::ScriptValue::fromInt(1));

        std::string scriptCode(loadedScript->data.begin(), loadedScript->data.end());
        if (!engine->executeString(scriptCode)) {
            spdlog::error("Script execution failed: {}", engine->getLastError().empty() ? "unknown error" : engine->getLastError());
            return true;
        }

        spdlog::info("Embedded script completed successfully");
        return true;
#else
        spdlog::error("Embedded script execution requires Lua support");
        return true;
#endif
    } catch (const std::exception& e) {
        spdlog::error("Exception while running embedded script: {}", e.what());
        return true;
    }
}

int runGuiMode() {
    spdlog::info("Starting GUI mode...");
    return wingman::runtime::commands::startCommand("agent.toml");
}

} // namespace

int main(int argc, char** argv) {
    // mcp mode: stdout carries newline-delimited JSON-RPC frames, so any log written to
    // stdout would corrupt the protocol stream -- clear all default logger sinks and
    // attach stderr instead (_mt: the script timeout path detaches a worker thread, and
    // background threads may still log). Other commands keep stdout console logging.
    const bool mcpMode = argc > 1 && std::string(argv[1]) == "mcp";
    auto& sinks = spdlog::default_logger()->sinks();
    if (mcpMode) {
        sinks.clear();
        sinks.push_back(std::make_shared<spdlog::sinks::stderr_color_sink_mt>());
    } else {
        sinks.push_back(std::make_shared<spdlog::sinks::stdout_color_sink_st>());
    }
    // Forward runtime logs to the local IPC event buffer for the GUI's live log panel
    // to poll (callback sink, writes to neither stdout nor stderr, retained in mcp mode)
    sinks.push_back(wingman::runtime::createEventLogSink());
    spdlog::set_level(spdlog::level::info);
    spdlog::set_pattern("[%H:%M:%S.%e] [%^%l%$] %v");

    // Crash reporting: initialize as early as possible once the sinks are ready, to
    // cover all subsequent command paths; on failure it degrades internally to no
    // collection without affecting process usability.
    wingman::runtime::setupCrashReporting(argc > 0 ? argv[0] : nullptr);

#ifdef WINGMAN_HAS_LUA
    wingman::lua::registerLuaEngine();
#endif
#ifdef WINGMAN_ENABLE_PYTHON
    wingman::python::registerPythonEngine();
#endif

    if (argc == 1) {
        if (runEmbeddedScript()) {
            return 0;
        }
        return runGuiMode();
    }

    std::vector<std::string> args;
    args.reserve(static_cast<size_t>(argc - 1));
    for (int i = 1; i < argc; ++i) {
        args.emplace_back(argv[i]);
    }

    return wingman::runtime::dispatchCommand(args);
}
