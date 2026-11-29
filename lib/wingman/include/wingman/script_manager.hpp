#pragma once

#include "wingman/script/iscript_engine.hpp"
#include "wingman/script/script_engine_factory.hpp"
#include <string>
#include <unordered_map>
#include <vector>
#include <mutex>
#include <memory>
#include <functional>
#include <filesystem>
#include <thread>
#include <atomic>

namespace wingman {

// Script configuration
struct ScriptConfig {
	ScriptConfig() = default;
	ScriptConfig(const ScriptConfig& other)
		: name(other.name),
		  path(other.path),
		  autoReload(other.autoReload),
		  sandboxed(other.sandboxed),
		  timeoutMs(other.timeoutMs),
		  env(other.env) {}
	ScriptConfig(ScriptConfig&&) noexcept = default;
	ScriptConfig& operator=(const ScriptConfig& other) {
		if (this != &other) {
			name = other.name;
			path = other.path;
			autoReload = other.autoReload;
			sandboxed = other.sandboxed;
			timeoutMs = other.timeoutMs;
			env = other.env;
		}
		return *this;
	}
	ScriptConfig& operator=(ScriptConfig&&) noexcept = default;

	std::string name;
	std::string path;
	bool autoReload = false;
	bool sandboxed = false;
	int timeoutMs = 30000;
	std::unordered_map<std::string, std::string> env;
};

// Script state
enum class ScriptState {
	unloaded,
	loaded,
	starting,   // Starting up (initializing the engine)
	running,
	paused,
	stopping,   // Stopping
	completed,  // Completed normally
	error
};

// Execution statistics (accumulated in-process, not persisted). Semantics:
// runCount counts at run start (including runs that timed out / were stopped /
// superseded); successCount/failCount count only when the final outcome is
// attributed to the current generation (a user-initiated stop counts as neither
// success nor failure; failure = execution failure / timeout / thread start
// failure); duration accumulates only for runs that reach a final outcome.
struct ScriptStats {
	uint64_t runCount = 0;
	uint64_t successCount = 0;
	uint64_t failCount = 0;
	uint64_t lastDurationMs = 0;
	uint64_t totalDurationMs = 0;
	uint64_t lastRunAt = 0;  // Start time of the most recent run (epoch ms)
};

// Script info
struct ScriptInfo {
	ScriptConfig config;
	ScriptState state = ScriptState::unloaded;
	std::string lastError;
	uint64_t lastModified = 0;
	uint64_t lastLoaded = 0;
	ScriptStats stats;

	// Cooperative stop request: set by stopScript; the wait loop in
	// runScriptInternal polls it outside m_mutex (hence it must be atomic).
	// atomic is not copyable, so copy the current value explicitly here to
	// preserve ScriptInfo's value semantics (getAllScriptInfos still copies).
	std::atomic<bool> stopRequested{false};

	// Run generation: incremented each time a new execution begins (first
	// locked section of runScriptInternal). Lets a finishing wait thread tell
	// whether it has been superseded by a newer run (reload on a running
	// script stops it and immediately restarts, producing two coexisting
	// generations); when superseded, do not write state or touch the engine.
	uint32_t runGeneration = 0;

	// Language-agnostic script engine instance
	// shared_ptr: co-owned by the execution thread and ScriptManager — after
	// runScript times out and detaches, the thread keeps running the script to
	// completion, so the manager side must be able to drop its reference first
	// (otherwise the next run would reuse the same engine concurrently with
	// the detached thread)
	std::shared_ptr<script::IScriptEngine> engine;
	std::string language;

	// Script stored data
	std::unordered_map<std::string, std::string> data;

	// The atomic member deletes the implicit copy; an explicit copy constructor
	// is provided (copies stopRequested by value), and the user-declared copy
	// constructor also suppresses the implicit move — rvalue initialization
	// falls back to copy, preserving value semantics
	ScriptInfo() = default;
	ScriptInfo(const ScriptInfo& other)
		: config(other.config),
		  state(other.state),
		  lastError(other.lastError),
		  lastModified(other.lastModified),
		  lastLoaded(other.lastLoaded),
		  stats(other.stats),
		  stopRequested(other.stopRequested.load()),
		  runGeneration(other.runGeneration),
		  engine(other.engine),
		  language(other.language),
		  data(other.data) {}
	ScriptInfo& operator=(const ScriptInfo&) = delete;
};

// Sandbox configuration
struct SandboxConfig {
	bool disableIO = false;
	bool disableOS = false;
	bool disableDebug = false;
	bool disablePackage = false;
	bool disableCoroutine = false;
	uint64_t memoryLimit = 100 * 1024 * 1024;
	uint64_t instructionLimit = 1000000;
	uint64_t timeLimitMs = 30000;
};

// Script events
enum class ScriptEvent {
	loaded,
	unloaded,
	started,
	stopped,
	error,
	reloaded
};

using ScriptEventCallback = std::function<void(const std::string& scriptName, ScriptEvent event, const std::string& message)>;
using ScriptOutputCallback = std::function<void(const std::string& scriptName, const std::string& output)>;

class ScriptManager {
public:
	ScriptManager();
	~ScriptManager();

	// ========== Script Loading Management ==========

	bool loadScript(const std::string& name, const std::string& path, const ScriptConfig& config = {});
	bool unloadScript(const std::string& name);
	bool reloadScript(const std::string& name);
	bool checkReload(const std::string& name);
	void checkAllReloads();

	// ========== Script Execution ==========

	bool runScript(const std::string& name);
	bool stopScript(const std::string& name);
	bool pauseScript(const std::string& name);
	bool resumeScript(const std::string& name);

	bool callFunction(const std::string& name, const std::string& func,
	                  const std::vector<std::string>& args = {},
	                  std::string* result = nullptr);

	// ========== Configuration Management ==========

	bool loadConfig(const std::string& path);
	bool saveConfig(const std::string& path);
	std::string getConfig(const std::string& key, const std::string& defaultValue = "");
	void setConfig(const std::string& key, const std::string& value);
	std::string getEnv(const std::string& key) const;
	void setEnv(const std::string& key, const std::string& value);

	// ========== State Query ==========

	std::shared_ptr<ScriptInfo> getScriptInfo(const std::string& name);
	std::vector<ScriptInfo> getAllScriptInfos() const;
	std::vector<std::string> getScriptNames() const;
	std::vector<std::string> getRunningScripts() const;
	bool hasScript(const std::string& name) const;

	// ========== Engine Access ==========

	// Get the script engine instance
	script::IScriptEngine* getEngine(const std::string& name);

	// Detect language from file path
	std::string detectLanguage(const std::string& path) const;

	// Get all available languages
	std::vector<std::string> getAvailableLanguages() const;

	// ========== Event Callbacks ==========

	void setEventCallback(ScriptEventCallback callback);
	void setOutputCallback(ScriptOutputCallback callback);
	void logScriptOutput(const std::string& scriptName, const std::string& output);

	// ========== Sandbox Management ==========

	void setSandboxConfig(const SandboxConfig& config);
	const SandboxConfig& getSandboxConfig() const;

	// ========== Hot Reload Control ==========

	void setAutoReload(const std::string& name, bool enabled);
	void setGlobalAutoReload(bool enabled);
	void startHotReload();
	void stopHotReload();

private:
	mutable std::mutex m_mutex;
	std::unordered_map<std::string, std::shared_ptr<ScriptInfo>> m_scripts;
	std::unordered_map<std::string, std::string> m_config;
	std::unordered_map<std::string, std::string> m_env;
	SandboxConfig m_sandboxConfig;
	ScriptEventCallback m_eventCallback;
	ScriptOutputCallback m_outputCallback;
	bool m_globalAutoReload = false;
	std::atomic<bool> m_hotReloadRunning{false};
	std::thread m_hotReloadThread;

	// Create engine and register all modules
	std::unique_ptr<script::IScriptEngine> createEngineForLanguage(const std::string& language, const ScriptConfig& scriptConfig);

	// Private helpers (caller must NOT hold m_mutex)
	uint64_t getFileModifiedTime(const std::string& path);
	bool loadJsonConfig(const std::string& path);
	bool loadIniConfig(const std::string& path);

	// Internal implementations (caller must hold m_mutex)
	bool stopScript_Locked(const std::string& name);
	bool unloadScript_Locked(const std::string& name);
	bool reloadScript_Locked(const std::string& name);
	bool checkReload_Locked(const std::string& name);
	std::vector<std::string> getScriptNames_Locked() const;

	// Runs script execution outside m_mutex.
	bool runScriptInternal(const std::string& name);
};

} // namespace wingman
