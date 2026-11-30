#include "wingman/lua/lua_script_engine.hpp"
#include "wingman/lua/lua_marshal.hpp"
#include "wingman/script/script_engine_factory.hpp"
#include "wingman/event.hpp"
#include <memory>
#include <iostream>

namespace wingman {
namespace script {
namespace modules {
	void cleanupFsmModule();
	void cleanupMacroModule();
	void cleanupMlModule();
	void cleanupTimerModule();
}
}
}

namespace wingman {
namespace lua {

LuaScriptEngine::LuaScriptEngine() = default;

LuaScriptEngine::~LuaScriptEngine() {
	shutdown();
}

bool LuaScriptEngine::initialize(const script::EngineConfig& config) {
	if (initialized_) return true;

	try {
		if (config.sandboxed) {
			// Sandbox mode: only open safe libraries
			lua_.open_libraries(
				sol::lib::base,
				sol::lib::string,
				sol::lib::table,
				sol::lib::math
			);
			// Explicitly remove dangerous modules (even though they weren't loaded above)
			applySandbox(config);
		} else {
			// Non-sandbox mode: open all libraries
			lua_.open_libraries(
				sol::lib::base,
				sol::lib::package,
				sol::lib::string,
				sol::lib::table,
				sol::lib::math,
				sol::lib::io,
				sol::lib::os,
				sol::lib::debug
			);
		}

		// Set environment variables into the registry
		for (const auto& [k, v] : config.env) {
			lua_[std::string("_ENV_") + k] = v;
		}

		// Create the wingman table to hold all modules
		lua_["wingman"] = lua_.create_table();

		// Set up require("wingman") support.
		// Non-sandbox: the package.preload["wingman"] hook. Sandbox: applySandbox
		// already installs a controlled require shim (resolves the wingman table
		// only), reachable even without package.
		// Two lessons from history: the prelude once ran unconditionally and
		// referenced package, nil under sandbox, throwing outright — sandbox
		// scripts (the only path to GUI script.start, where StandaloneMode forces
		// sandboxed=true) failed at startup 100% of the time; later, setting
		// require to nil outright made every sample script's require("wingman")
		// fail with attempt to call a nil value.
		if (!config.sandboxed) {
			lua_.script(R"(
				local wingmanTable = wingman
				package.preload["wingman"] = function()
					return wingmanTable
				end
			)");
		}

		initialized_ = true;
		return true;
	} catch (const std::exception& e) {
		lastError_ = e.what();
		return false;
	}
}

void LuaScriptEngine::shutdown() {
	if (initialized_) {
		lua_ = sol::state();
		// Note: Event subscriptions with lua_ callbacks will become invalid
		// They will be safely skipped during event dispatch due to exception handling
		// The EventHub cleanup is NOT called here to avoid affecting other scripts
		// Clear FSM global state
		script::modules::cleanupFsmModule();
		script::modules::cleanupMacroModule();
		script::modules::cleanupMlModule();
		// Cancel timers created by this script (callbacks hold engine-owned callables)
		script::modules::cleanupTimerModule();
		initialized_ = false;
	}
}

bool LuaScriptEngine::executeFile(const std::string& path) {
	if (!initialized_) return false;

	try {
		auto result = lua_.safe_script_file(path);
		if (!result.valid()) {
			sol::error err = result;
			lastError_ = err.what();
			return false;
		}
		return true;
	} catch (const std::exception& e) {
		lastError_ = e.what();
		return false;
	}
}

bool LuaScriptEngine::executeString(const std::string& code) {
	if (!initialized_) return false;

	try {
		auto result = lua_.safe_script(code);
		if (!result.valid()) {
			sol::error err = result;
			lastError_ = err.what();
			return false;
		}
		return true;
	} catch (const std::exception& e) {
		lastError_ = e.what();
		return false;
	}
}

bool LuaScriptEngine::callFunction(const std::string& name,
                                   const std::vector<script::ScriptValue>& args,
                                   script::ScriptValue& result) {
	if (!initialized_) return false;

	sol::protected_function func = lua_[name];
	if (!func.valid()) {
		lastError_ = "Function not found: " + name;
		return false;
	}

	// Build the sol call arguments
	std::vector<sol::object> luaArgs;
	luaArgs.reserve(args.size());
	sol::state_view sv(lua_);
	for (const auto& arg : args) {
		luaArgs.push_back(toLuaObject(sv, arg));
	}

	// Call
	auto callResult = func(sol::as_args(luaArgs));
	if (!callResult.valid()) {
		sol::error err = callResult;
		lastError_ = err.what();
		return false;
	}

	sol::object retObj = callResult[0];
	result = toScriptValue(retObj);
	return true;
}

void LuaScriptEngine::registerModule(const script::ModuleDescriptor& module) {
	if (!initialized_) return;

	sol::table tbl = lua_.create_table();
	sol::state_view sv(lua_);

	for (const auto& fn : module.functions) {
		// Copy the ScriptFunction into the lambda capture; lifetime managed by the Lua GC
		script::ScriptFunction funcCopy = fn.func;
		tbl[fn.name] = [sv, funcCopy = std::move(funcCopy)](sol::variadic_args va) mutable -> sol::object {
			std::vector<script::ScriptValue> args;
			args.reserve(va.size());
			for (const auto& a : va) {
				args.push_back(toScriptValue(sol::object(a)));
			}

			script::ScriptValue result;
			try {
				result = funcCopy(args);
			} catch (const std::exception& e) {
				// sol2 propagates exceptions thrown from Lua
				throw sol::error(e.what());
			}

			return toLuaObject(sv, result);
		};
	}

	// Register the module under the wingman namespace
	lua_["wingman"][module.name] = tbl;
}

void LuaScriptEngine::setGlobal(const std::string& name, const script::ScriptValue& value) {
	if (!initialized_) return;
	lua_[name] = toLuaObject(lua_, value);
}

script::ScriptValue LuaScriptEngine::getGlobal(const std::string& name) {
	if (!initialized_) return script::ScriptValue::null();
	sol::object obj = lua_[name];
	return toScriptValue(obj);
}

std::string LuaScriptEngine::getLastError() const {
	return lastError_;
}

std::string LuaScriptEngine::getLanguageName() const {
	return "lua";
}

std::vector<std::string> LuaScriptEngine::getSupportedExtensions() const {
	return {".lua"};
}

void LuaScriptEngine::enableSandbox(const script::EngineConfig& config) {
	sandboxed_ = true;
	applySandbox(config);
}

void LuaScriptEngine::disableSandbox() {
	if (!initialized_) return;
	lua_.open_libraries(sol::lib::io, sol::lib::os, sol::lib::debug);
	sandboxed_ = false;
}

void LuaScriptEngine::setOutputCallback(const std::function<void(const std::string&)>& callback) {
	outputCallback_ = callback;
	if (!initialized_) return;
	// Override the built-in print: collect the variadic args (tab-separated,
	// matching Lua's default behavior) and forward them to the callback.
	// Non-string values are converted with Lua's own tostring so number/boolean
	// formatting matches the native behavior.
	lua_.set_function("print", [this](sol::variadic_args args) {
		std::string msg;
		for (auto it = args.cbegin(); it != args.cend(); ++it) {
			if (!msg.empty()) msg += "\t";
			sol::object obj(*it);
			if (obj.get_type() == sol::type::string) {
				msg += obj.as<std::string>();
			} else {
				sol::function tostring = lua_["tostring"];
				if (tostring.valid()) {
					msg += tostring(obj);
				}
			}
		}
		if (outputCallback_) outputCallback_(msg);
	});
}

void LuaScriptEngine::applySandbox(const script::EngineConfig& /*config*/) {
	// Remove dangerous libraries and functions
	lua_["io"] = sol::lua_nil;
	lua_["os"] = sol::lua_nil;
	lua_["debug"] = sol::lua_nil;
	lua_["package"] = sol::lua_nil;
	// Remove file-loading functions
	lua_["dofile"] = sol::lua_nil;
	lua_["loadfile"] = sol::lua_nil;
	lua_["load"] = sol::lua_nil;
	// Replace require with a controlled shim rather than disabling it: samples
	// and docs uniformly use the require("wingman") idiom (H-SD1 in
	// docs/审计-文档一致性.md).  // i18n-keep: on-disk docs filename
	// All modules already hang off the in-memory wingman table. The shim
	// resolves only that table and errors out explicitly for any other module
	// name; package/dofile/loadfile/load remain nil, leaving no disk-read path
	// open.
	lua_.script(R"(
		require = function(name)
			if name == "wingman" then
				return wingman
			end
			error("sandbox: module not allowed: " .. tostring(name), 2)
		end
	)");
}

// ========== Self-registration ==========

namespace {
struct LuaEngineAutoRegistrar {
	LuaEngineAutoRegistrar() {
		script::ScriptEngineFactory::instance().registerEngine("lua", []() {
			return std::make_unique<LuaScriptEngine>();
		});
	}
};
} // anonymous namespace

void registerLuaEngine() {
	static LuaEngineAutoRegistrar registrar;
}

} // namespace lua
} // namespace wingman
