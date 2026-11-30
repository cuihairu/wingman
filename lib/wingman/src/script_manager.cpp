#include "wingman/script_manager.hpp"
#include "wingman/script/module_registry.hpp"

#include <fstream>
#include <sstream>
#include <chrono>
#include <thread>
#include <algorithm>
#include <utility>
#include <future>
#include <atomic>
#include <nlohmann/json.hpp>
#include "platform/script_helpers.hpp"

namespace wingman {

namespace {

// Active execution states: the execution thread is (or is about to be) using this script's
// engine instance. Leaving any of these states must go through stopScript_Locked (cooperative
// stop + releasing the manager-side engine reference); otherwise a later rerun may reuse an
// engine the execution thread is still using (data race).
bool isActiveScriptState(ScriptState state) {
	return state == ScriptState::running ||
	       state == ScriptState::paused ||
	       state == ScriptState::starting ||
	       state == ScriptState::stopping;
}

} // namespace

// ========== ScriptManager Implementation ==========

ScriptManager::ScriptManager() = default;

ScriptManager::~ScriptManager() {
	stopHotReload();
	for (auto& pair : m_scripts) {
		if (pair.second->engine) {
			pair.second->engine->shutdown();
			pair.second->engine.reset();
		}
	}
}

// ========== Engine Creation ==========

std::unique_ptr<script::IScriptEngine> ScriptManager::createEngineForLanguage(const std::string& language, const ScriptConfig& scriptConfig) {
	auto engine = script::ScriptEngineFactory::instance().createEngine(language);
	if (!engine) return nullptr;

	script::EngineConfig config;
	// Use script's sandboxed config instead of hardcoded false
	config.sandboxed = scriptConfig.sandboxed;
	config.memoryLimit = m_sandboxConfig.memoryLimit;
	config.instructionLimit = m_sandboxConfig.instructionLimit;
	config.timeLimitMs = m_sandboxConfig.timeLimitMs;
	config.env = m_env;

	if (!engine->initialize(config)) {
		return nullptr;
	}

	// Register all module descriptors
	script::modules::registerAllModules(*engine);

	return engine;
}

// ========== Script Loading Management ==========

bool ScriptManager::loadScript(const std::string& name, const std::string& path, const ScriptConfig& config) {
	ScriptEventCallback callback;
	std::vector<std::pair<ScriptEvent, std::string>> events;

	{
		std::lock_guard<std::mutex> lock(m_mutex);

		if (!std::filesystem::exists(path)) {
			callback = m_eventCallback;
			events.emplace_back(ScriptEvent::error, "file not found: " + path);
		} else {
			if (m_scripts.find(name) != m_scripts.end()) {
				unloadScript_Locked(name);
				events.emplace_back(ScriptEvent::unloaded, "");
			}

			auto info = std::make_shared<ScriptInfo>();
			info->config = config;
			info->config.name = name;
			info->config.path = path;
			info->lastModified = getFileModifiedTime(path);
			info->language = detectLanguage(path);

			m_scripts[name] = std::move(info);

			callback = m_eventCallback;
			events.emplace_back(ScriptEvent::loaded, "");
		}
	}

	if (callback) {
		for (const auto& [event, message] : events) {
			callback(name, event, message);
		}
	}
	return !events.empty() && events.back().first == ScriptEvent::loaded;
}

bool ScriptManager::unloadScript(const std::string& name) {
	ScriptEventCallback callback;
	bool unloaded = false;

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		unloaded = unloadScript_Locked(name);
		if (unloaded) {
			callback = m_eventCallback;
		}
	}

	if (unloaded && callback) {
		callback(name, ScriptEvent::unloaded, "");
	}
	return unloaded;
}

bool ScriptManager::unloadScript_Locked(const std::string& name) {
	auto it = m_scripts.find(name);
	if (it == m_scripts.end()) {
		return false;
	}

	if (isActiveScriptState(it->second->state)) {
		stopScript_Locked(name);
	}

	m_scripts.erase(it);
	return true;
}

bool ScriptManager::reloadScript(const std::string& name) {
	ScriptEventCallback callback;
	bool reloaded = false;
	bool restart = false;

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_scripts.find(name);
		restart = it != m_scripts.end() && isActiveScriptState(it->second->state);
		reloaded = reloadScript_Locked(name);
		if (reloaded) {
			callback = m_eventCallback;
		}
	}

	if (reloaded && restart) {
		runScript(name);
	}

	if (reloaded && callback) {
		callback(name, ScriptEvent::reloaded, "");
	}
	return reloaded;
}

bool ScriptManager::reloadScript_Locked(const std::string& name) {
	auto it = m_scripts.find(name);
	if (it == m_scripts.end()) {
		return false;
	}

	auto& info = it->second;
	bool wasActive = isActiveScriptState(info->state);

	if (wasActive) {
		stopScript_Locked(name);
	}

	info->lastModified = getFileModifiedTime(info->config.path);
	info->state = ScriptState::loaded;
	info->lastError.clear();

	return true;
}

bool ScriptManager::checkReload(const std::string& name) {
	bool restart = false;
	bool reloaded = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_scripts.find(name);
		restart = it != m_scripts.end() && isActiveScriptState(it->second->state);
		reloaded = checkReload_Locked(name);
	}

	if (reloaded && restart) {
		runScript(name);
	}
	return reloaded;
}

bool ScriptManager::checkReload_Locked(const std::string& name) {
	auto it = m_scripts.find(name);
	if (it == m_scripts.end()) {
		return false;
	}

	auto& info = it->second;
	if (!info->config.autoReload && !m_globalAutoReload) {
		return false;
	}

	uint64_t currentModified = getFileModifiedTime(info->config.path);
	if (currentModified > info->lastModified) {
		return reloadScript_Locked(name);
	}

	return false;
}

void ScriptManager::checkAllReloads() {
	std::vector<std::string> restartNames;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		std::vector<std::string> names = getScriptNames_Locked();
		for (const auto& name : names) {
			auto it = m_scripts.find(name);
			bool restart = it != m_scripts.end() && isActiveScriptState(it->second->state);
			if (checkReload_Locked(name) && restart) {
				restartNames.push_back(name);
			}
		}
	}

	for (const auto& name : restartNames) {
		runScript(name);
	}
}

// ========== Script Execution ==========

bool ScriptManager::runScript(const std::string& name) {
	ScriptEventCallback callback;
	ScriptEvent event = ScriptEvent::started;
	std::string message;
	bool result = false;
	bool hasEvent = false;

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_scripts.find(name);
		if (it != m_scripts.end()) {
			callback = m_eventCallback;
		}
	}

	result = runScriptInternal(name);

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_scripts.find(name);
		if (it != m_scripts.end()) {
			callback = m_eventCallback;
			if (result) {
				event = ScriptEvent::started;
				hasEvent = true;
			} else if (it->second->state == ScriptState::error) {
				event = ScriptEvent::error;
				message = it->second->lastError;
				hasEvent = true;
			}
		}
	}

	if (hasEvent && callback) {
		callback(name, event, message);
	}
	return result;
}

bool ScriptManager::runScriptInternal(const std::string& name) {
	std::shared_ptr<ScriptInfo> infoPtr;
	std::shared_ptr<script::IScriptEngine> engineToRun;
	uint32_t myGeneration = 0;

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_scripts.find(name);
		if (it == m_scripts.end()) {
			return false;
		}

		infoPtr = it->second;

		// Reentrancy guard: under the synchronous execution model, running/starting/paused/stopping
		// all mean the execution thread is (or is about to be) using the current engine instance.
		// Allowing a rerun would let two execution threads reuse the same engine concurrently (data
		// race). The old implementation stopped and restarted a running script here, but running
		// was never reachable (see the comment at the running assignment below), so that branch
		// was effectively dead code.
		if (isActiveScriptState(infoPtr->state)) {
			infoPtr->lastError = "script is already running: " + name;
			return false;
		}

		// Mark as starting (initializing engine)
		infoPtr->state = ScriptState::starting;
		infoPtr->lastError.clear();
		infoPtr->stopRequested = false;
		++infoPtr->runGeneration;
		myGeneration = infoPtr->runGeneration;

		// Execution stats: count at launch and reset lastDurationMs (whether a terminal outcome
		// belongs to this generation is guarded by the superseded check at each terminal point;
		// a superseded run does not modify any field outside its own generation's stats — but
		// lastRunAt/lastDurationMs have no generation ownership semantics, so overwrite directly)
		++infoPtr->stats.runCount;
		infoPtr->stats.lastRunAt = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::system_clock::now().time_since_epoch()
		).count();
		infoPtr->stats.lastDurationMs = 0;

		// Create engine instance
		if (!infoPtr->engine) {
			infoPtr->engine = createEngineForLanguage(infoPtr->language, infoPtr->config);
			if (!infoPtr->engine) {
				infoPtr->state = ScriptState::error;
				infoPtr->lastError = "failed to create engine for language: " + infoPtr->language;
				return false;
			}
			// Route the script engine's print/stdout to logScriptOutput (dispatched via
			// m_outputCallback).
			auto scriptName = infoPtr->config.name;
			infoPtr->engine->setOutputCallback([this, scriptName](const std::string& output) {
				logScriptOutput(scriptName, output);
			});
		}

		// Set environment variables
		for (const auto& [k, v] : infoPtr->config.env) {
			infoPtr->engine->setGlobal(k, script::ScriptValue::fromString(v));
		}

		// The execution reference must be taken under the lock: reading it outside the lock
		// races with a concurrent stopScript_Locked's engine.reset() (could yield a null
		// reference)
		engineToRun = infoPtr->engine;
	}

	// Execute script file with timeout support
	// Note: true interruptibility requires engine-level cooperation (e.g., debug hooks)
	// This implementation provides timeout detection and state cleanup, but the engine
	// may continue running in the background until it naturally completes or fails.
	// The timeout/cooperative-stop paths detach the execution thread, so everything living
	// across the detach must be captured by value (a previous version captured local stack
	// objects by reference; the thread wrote to dangling references after the main thread
	// returned, causing observed segfaults). The engine is shared with the thread via shared_ptr;
	// the manager side only drops its reference (never shutdown — that would destroy the
	// lua_State the execution thread is using). After detach, the thread destroys the engine
	// naturally when it finishes, so reruns/unloads never reuse the same engine concurrently
	// with an active execution.
	auto scriptDone = std::make_shared<std::atomic<bool>>(false);
	auto scriptSuccess = std::make_shared<std::atomic<bool>>(false);
	const std::string scriptPath = infoPtr->config.path;
	const auto runStart = std::chrono::steady_clock::now();
	const auto elapsedMs = [&runStart]() -> uint64_t {
		return static_cast<uint64_t>(
			std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::steady_clock::now() - runStart
			).count());
	};
	std::thread execThread;

	// Launch execution in a worker thread
	try {
		execThread = std::thread([engineToRun, scriptPath, scriptDone, scriptSuccess]() {
			scriptSuccess->store(engineToRun->executeFile(scriptPath));
			scriptDone->store(true);
		});
	} catch (const std::exception& e) {
		// A thread creation failure must not leave the state at starting: the reentrancy guard
		// would permanently reject subsequent run/stop calls
		std::lock_guard<std::mutex> lock(m_mutex);
		infoPtr->state = ScriptState::error;
		infoPtr->lastError = std::string("failed to launch execution thread: ") + e.what();
		infoPtr->stats.failCount++;
		infoPtr->engine.reset();
		return false;
	}

	{
		// The execution thread has started: transition the state machine to running. The previous
		// implementation never entered running (the only assignment point in this file was in
		// resumeScript, while resume required paused and pause required running — a deadlock
		// cycle), leaving the pause/resume success paths and the running/paused state mappings
		// all unreachable (structural defect registered by the 2026-09-29 coverage scan).
		// Re-check that the state is still this run's starting before transitioning: a concurrent
		// stop may already have set stopping, and a newer run (runGeneration changed) must not be
		// transitioned on this run's behalf either.
		std::lock_guard<std::mutex> lock(m_mutex);
		if (infoPtr->state == ScriptState::starting && infoPtr->runGeneration == myGeneration) {
			infoPtr->state = ScriptState::running;
		}
	}

	// Get timeout from config
	int timeoutMs = infoPtr->config.timeoutMs > 0 ? infoPtr->config.timeoutMs : 30000;

	// Wait for completion / cooperative stop / timeout
	auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
	bool timedOut = false;
	bool stopRequested = false;

	while (true) {
		if (scriptDone->load()) {
			break;
		}
		if (infoPtr->stopRequested.load()) {
			stopRequested = true;
			break;
		}
		if (std::chrono::steady_clock::now() >= deadline) {
			timedOut = true;
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}

	if (timedOut || stopRequested) {
		// Timeout and cooperative stop share the same finalization: set the terminal state +
		// detach the execution thread + release the manager-side engine (the thread-side
		// shared_ptr keeps it alive and destroys it naturally when the run finishes; the script
		// may keep running in the background until it naturally completes/fails — engine-level
		// interruption [instruction hooks] is registered as a separate follow-up item).
		std::lock_guard<std::mutex> lock(m_mutex);
		// Detach the thread to let it complete independently
		if (execThread.joinable()) {
			execThread.detach();
		}
		auto it = m_scripts.find(name);
		const bool superseded = it == m_scripts.end() || it->second != infoPtr ||
		                        infoPtr->runGeneration != myGeneration;
		if (!superseded) {
			// Only dispose of this run's engine; when superseded, infoPtr->engine belongs to a
			// newer run
			infoPtr->engine.reset();
			if (timedOut) {
				infoPtr->state = ScriptState::error;
				infoPtr->lastError = "Script execution timeout after " + std::to_string(timeoutMs) + "ms";
				infoPtr->stats.failCount++;
				infoPtr->stats.lastDurationMs = elapsedMs();
				infoPtr->stats.totalDurationMs += infoPtr->stats.lastDurationMs;
			} else {
				// Stop requested by stopScript: terminal state is loaded (distinct from
				// completed/error); a user-initiated stop does not count as success or failure
				// and does not record elapsed time (runCount was already counted at launch)
				infoPtr->state = ScriptState::loaded;
				infoPtr->lastError.clear();
			}
		}
		return false;
	}

	// Execution completed - join the thread
	if (execThread.joinable()) {
		execThread.join();
	}

	// Check result
	if (!scriptSuccess->load()) {
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_scripts.find(name);
		if (it != m_scripts.end() && it->second == infoPtr &&
		    infoPtr->runGeneration == myGeneration) {
			infoPtr->state = ScriptState::error;
			infoPtr->lastError = engineToRun->getLastError();
			infoPtr->stats.failCount++;
			infoPtr->stats.lastDurationMs = elapsedMs();
			infoPtr->stats.totalDurationMs += infoPtr->stats.lastDurationMs;
		}
		return false;
	}

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_scripts.find(name);
		if (it == m_scripts.end() || it->second != infoPtr ||
		    infoPtr->runGeneration != myGeneration) {
			return false;
		}

		// Script execution completed successfully
		// Mark as completed since executeFile() has returned
		infoPtr->state = ScriptState::completed;
		infoPtr->lastLoaded = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch()
		).count();
		infoPtr->stats.successCount++;
		infoPtr->stats.lastDurationMs = elapsedMs();
		infoPtr->stats.totalDurationMs += infoPtr->stats.lastDurationMs;
	}

	return true;
}

bool ScriptManager::stopScript(const std::string& name) {
	ScriptEventCallback callback;
	bool stopped = false;

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		stopped = stopScript_Locked(name);
		if (stopped) {
			callback = m_eventCallback;
		}
	}

	if (stopped && callback) {
		callback(name, ScriptEvent::stopped, "");
	}
	return stopped;
}

bool ScriptManager::stopScript_Locked(const std::string& name) {
	auto it = m_scripts.find(name);
	if (it == m_scripts.end()) {
		return false;
	}

	if (it->second->state != ScriptState::running &&
		it->second->state != ScriptState::paused &&
		it->second->state != ScriptState::starting) {
		return false;
	}

	// Cooperative stop: only set the stop request + bookkeeping state; do not touch the engine.
	// The old implementation called engine->shutdown() + reset() directly — shutdown destroys
	// the lua_State the execution thread is using (sol::state rebuild), which is a use-after-free
	// under cross-thread concurrency (the successful stop path was only reachable via a
	// concurrent stop in the starting window and always entailed that race, which had never been
	// triggered before). Real engine-level interruption (Lua instruction hook / Python trace)
	// is registered as a separate follow-up item. Current semantics: let the execution thread
	// finish naturally (same detach + thread-side shared_ptr keep-alive model as the timeout
	// path), with runScriptInternal's wait loop finalizing once it sees stopRequested.
	it->second->stopRequested = true;
	it->second->state = ScriptState::stopping;

	// Release the manager-side engine reference (a reference-count operation, thread-safe):
	// this ensures a later rerun creates a fresh engine rather than concurrently reusing the old
	// one still executing. The engine object is kept alive by the execution thread's shared_ptr
	// and destroyed naturally when the run finishes.
	it->second->engine.reset();
	return true;
}

bool ScriptManager::pauseScript(const std::string& name) {
	// pause is a bookkeeping-level state: the underlying script thread is not suspended (no
	// engine-level pause hook) and execution continues until natural completion/timeout/stop;
	// the bookkeeping state affects the precondition checks of pause/resume/callFunction and the
	// state reporting (the Paused state observed by the GUI/remote side).
	std::lock_guard<std::mutex> lock(m_mutex);

	auto it = m_scripts.find(name);
	if (it == m_scripts.end()) {
		return false;
	}

	if (it->second->state != ScriptState::running) {
		return false;
	}

	it->second->state = ScriptState::paused;
	return true;
}

bool ScriptManager::resumeScript(const std::string& name) {
	std::lock_guard<std::mutex> lock(m_mutex);

	auto it = m_scripts.find(name);
	if (it == m_scripts.end()) {
		return false;
	}

	if (it->second->state != ScriptState::paused) {
		return false;
	}

	it->second->state = ScriptState::running;
	return true;
}

bool ScriptManager::callFunction(const std::string& name, const std::string& func,
                                const std::vector<std::string>& args,
                                std::string* result) {
	// Note: under the synchronous execution model, the running window = the engine is exclusively
	// owned by the execution thread; a cross-thread call at that point would operate on the same
	// engine concurrently with executeFile (data race). This interface was designed for an
	// asynchronous execution model (call a function of a resident script by name) and currently
	// has no production caller; an engine-level concurrency-safe call channel is registered
	// as a separate follow-up item together with the cooperative-stop hooks.
	std::lock_guard<std::mutex> lock(m_mutex);

	auto it = m_scripts.find(name);
	if (it == m_scripts.end() || it->second->state != ScriptState::running) {
		return false;
	}

	auto* engine = it->second->engine.get();
	if (!engine) {
		return false;
	}

	// Convert arguments
	std::vector<script::ScriptValue> svArgs;
	svArgs.reserve(args.size());
	for (const auto& arg : args) {
		svArgs.push_back(script::ScriptValue::fromString(arg));
	}

	script::ScriptValue svResult;
	if (!engine->callFunction(func, svArgs, svResult)) {
		it->second->lastError = engine->getLastError();
		return false;
	}

	// Convert result
	if (result) {
		if (svResult.isString()) {
			*result = svResult.asString();
		} else if (svResult.isBool()) {
			*result = svResult.asBool() ? "true" : "false";
		} else if (svResult.isInt()) {
			*result = std::to_string(svResult.asInt());
		} else if (svResult.isFloat()) {
			*result = std::to_string(svResult.asFloat());
		} else {
			*result = "";
		}
	}

	return true;
}

// ========== Configuration Management ==========

bool ScriptManager::loadConfig(const std::string& path) {
	std::lock_guard<std::mutex> lock(m_mutex);

	if (path.empty()) {
		return false;
	}

	if (path.size() > 5) {
		std::string ext = path.substr(path.size() - 5);
		std::transform(ext.begin(), ext.end(), ext.begin(),
					   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (ext == ".json") {
			return loadJsonConfig(path);
		}
	}

	if (path.size() > 4) {
		std::string ext = path.substr(path.size() - 4);
		std::transform(ext.begin(), ext.end(), ext.begin(),
					   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (ext == ".ini" || ext == ".cfg") {
			return loadIniConfig(path);
		}
	}

	return false;
}

bool ScriptManager::saveConfig(const std::string& path) {
	std::lock_guard<std::mutex> lock(m_mutex);

	std::ofstream file(path);
	if (!file.is_open()) {
		return false;
	}

	for (const auto& pair : m_config) {
		file << pair.first << "=" << pair.second << "\n";
	}

	return true;
}

std::string ScriptManager::getConfig(const std::string& key, const std::string& defaultValue) {
	std::lock_guard<std::mutex> lock(m_mutex);

	auto it = m_config.find(key);
	if (it != m_config.end()) {
		return it->second;
	}
	return defaultValue;
}

void ScriptManager::setConfig(const std::string& key, const std::string& value) {
	std::lock_guard<std::mutex> lock(m_mutex);
	m_config[key] = value;
}

std::string ScriptManager::getEnv(const std::string& key) const {
	std::lock_guard<std::mutex> lock(m_mutex);

	auto it = m_env.find(key);
	if (it != m_env.end()) {
		return it->second;
	}

	const std::string val = platform::readEnvironmentVariable(key);
	if (!val.empty()) {
		return val;
	}

	return "";
}

void ScriptManager::setEnv(const std::string& key, const std::string& value) {
	std::lock_guard<std::mutex> lock(m_mutex);
	m_env[key] = value;
}

// ========== State Query ==========

std::shared_ptr<ScriptInfo> ScriptManager::getScriptInfo(const std::string& name) {
	std::lock_guard<std::mutex> lock(m_mutex);

	auto it = m_scripts.find(name);
	if (it != m_scripts.end()) {
		return it->second;
	}
	return nullptr;
}

std::vector<std::string> ScriptManager::getScriptNames() const {
	std::lock_guard<std::mutex> lock(m_mutex);
	return getScriptNames_Locked();
}

std::vector<std::string> ScriptManager::getScriptNames_Locked() const {
	std::vector<std::string> names;
	names.reserve(m_scripts.size());
	for (const auto& pair : m_scripts) {
		names.push_back(pair.first);
	}
	return names;
}

std::vector<std::string> ScriptManager::getRunningScripts() const {
	std::lock_guard<std::mutex> lock(m_mutex);

	std::vector<std::string> names;
	for (const auto& pair : m_scripts) {
		if (pair.second->state == ScriptState::running) {
			names.push_back(pair.first);
		}
	}
	return names;
}

bool ScriptManager::hasScript(const std::string& name) const {
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_scripts.find(name) != m_scripts.end();
}

// ========== Engine Access ==========

script::IScriptEngine* ScriptManager::getEngine(const std::string& name) {
	std::lock_guard<std::mutex> lock(m_mutex);

	auto it = m_scripts.find(name);
	if (it != m_scripts.end()) {
		return it->second->engine.get();
	}
	return nullptr;
}

std::string ScriptManager::detectLanguage(const std::string& path) const {
	return script::ScriptEngineFactory::instance().detectLanguage(path);
}

std::vector<std::string> ScriptManager::getAvailableLanguages() const {
	return script::ScriptEngineFactory::instance().getAvailableLanguages();
}

// ========== Event Callbacks ==========

void ScriptManager::setEventCallback(ScriptEventCallback callback) {
	std::lock_guard<std::mutex> lock(m_mutex);
	m_eventCallback = std::move(callback);
}

void ScriptManager::setOutputCallback(ScriptOutputCallback callback) {
	std::lock_guard<std::mutex> lock(m_mutex);
	m_outputCallback = std::move(callback);
}

void ScriptManager::logScriptOutput(const std::string& scriptName, const std::string& output) {
	std::lock_guard<std::mutex> lock(m_mutex);
	if (m_outputCallback) {
		m_outputCallback(scriptName, output);
	}
}

std::vector<ScriptInfo> ScriptManager::getAllScriptInfos() const {
	std::lock_guard<std::mutex> lock(m_mutex);

	std::vector<ScriptInfo> infos;
	infos.reserve(m_scripts.size());
	for (const auto& pair : m_scripts) {
		ScriptInfo info;
		info.config = pair.second->config;
		info.state = pair.second->state;
		info.lastError = pair.second->lastError;
		info.lastModified = pair.second->lastModified;
		info.lastLoaded = pair.second->lastLoaded;
		info.language = pair.second->language;
		info.data = pair.second->data;
		infos.push_back(std::move(info));
	}
	return infos;
}

// ========== Sandbox Management ==========

void ScriptManager::setSandboxConfig(const SandboxConfig& config) {
	std::lock_guard<std::mutex> lock(m_mutex);
	m_sandboxConfig = config;
}

const SandboxConfig& ScriptManager::getSandboxConfig() const {
	return m_sandboxConfig;
}

// ========== Hot Reload Control ==========

void ScriptManager::setAutoReload(const std::string& name, bool enabled) {
	std::lock_guard<std::mutex> lock(m_mutex);

	auto it = m_scripts.find(name);
	if (it != m_scripts.end()) {
		it->second->config.autoReload = enabled;
	}
}

void ScriptManager::setGlobalAutoReload(bool enabled) {
	std::lock_guard<std::mutex> lock(m_mutex);
	m_globalAutoReload = enabled;
}

void ScriptManager::startHotReload() {
	std::lock_guard<std::mutex> lock(m_mutex);

	if (m_hotReloadRunning) {
		return;
	}

	m_hotReloadRunning = true;
	m_hotReloadThread = std::thread([this]() {
		while (m_hotReloadRunning) {
			std::this_thread::sleep_for(std::chrono::seconds(1));
			checkAllReloads();
		}
	});
}

void ScriptManager::stopHotReload() {
	std::thread threadToJoin;

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (!m_hotReloadRunning) {
			return;
		}
		m_hotReloadRunning = false;
		if (m_hotReloadThread.joinable()) {
			threadToJoin = std::move(m_hotReloadThread);
		}
	}

	// Join outside the lock to avoid deadlock with the hot-reload thread.
	// The thread checks m_hotReloadRunning every 1s, so join completes promptly.
	if (threadToJoin.joinable()) {
		threadToJoin.join();
	}
}

// ========== Private Helpers ==========

uint64_t ScriptManager::getFileModifiedTime(const std::string& path) {
	return platform::readFileModifiedTime(path);
}

	bool ScriptManager::loadJsonConfig(const std::string& path) {
		std::ifstream file(path);
		if (!file.is_open()) {
			return false;
		}

		try {
			auto j = nlohmann::json::parse(file);
			if (!j.is_object()) {
				return false;
			}

			for (auto it = j.begin(); it != j.end(); ++it) {
				if (it->is_string()) {
					m_config[it.key()] = it->get<std::string>();
				} else {
					m_config[it.key()] = it->dump();
				}
			}
			return true;
		} catch (const nlohmann::json::exception&) {
			return false;
		}
	}

bool ScriptManager::loadIniConfig(const std::string& path) {
	std::ifstream file(path);
	if (!file.is_open()) {
		return false;
	}

	std::string line;
	while (std::getline(file, line)) {
		if (line.empty() || line[0] == ';' || line[0] == '#') {
			continue;
		}

		size_t pos = line.find('=');
		if (pos != std::string::npos) {
			std::string key = line.substr(0, pos);
			std::string value = line.substr(pos + 1);

			key.erase(0, key.find_first_not_of(" \t"));
			key.erase(key.find_last_not_of(" \t") + 1);
			value.erase(0, value.find_first_not_of(" \t"));
			value.erase(value.find_last_not_of(" \t") + 1);

			m_config[key] = value;
		}
	}

	return true;
}

} // namespace wingman
