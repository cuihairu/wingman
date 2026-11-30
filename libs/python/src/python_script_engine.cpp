#include "wingman/python/python_script_engine.hpp"
#include "wingman/python/python_marshal.hpp"
#include "wingman/script/script_engine_factory.hpp"
#include "wingman/event.hpp"
#include <pybind11/eval.h>
#include <pybind11/gil_simple.h>
#include <memory>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <mutex>
#include <unordered_map>

namespace wingman {
namespace script {
namespace modules {
	void cleanupFsmModule();
	void cleanupTimerModule();
}
}
}

namespace wingman {
namespace python {

// Tracks whether the CPython interpreter has been initialized (shared globally; initialized only once per process)
static bool g_interpreterInitialized = false;

namespace {
std::mutex g_outputCallbacksMutex;
std::unordered_map<uintptr_t, std::function<void(const std::string&)>> g_outputCallbacks;
std::unordered_map<uintptr_t, std::string> g_stdoutBuffers;
std::unordered_map<uintptr_t, std::string> g_stderrBuffers;

void forwardCapturedOutput(uintptr_t engineId, const std::string& text) {
	std::function<void(const std::string&)> callback;
	{
		std::lock_guard<std::mutex> lock(g_outputCallbacksMutex);
		auto it = g_outputCallbacks.find(engineId);
		if (it != g_outputCallbacks.end()) {
			callback = it->second;
		}
	}

	if (callback) {
		callback(text);
	}
}

void captureStreamWrite(uintptr_t engineId, bool isStderr, const std::string& text) {
	if (text.empty()) return;

	std::vector<std::string> completedLines;
	{
		std::lock_guard<std::mutex> lock(g_outputCallbacksMutex);
		auto& buffer = isStderr ? g_stderrBuffers[engineId] : g_stdoutBuffers[engineId];
		buffer += text;

		size_t newlinePos = std::string::npos;
		while ((newlinePos = buffer.find('\n')) != std::string::npos) {
			std::string line = buffer.substr(0, newlinePos);
			if (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			completedLines.push_back(std::move(line));
			buffer.erase(0, newlinePos + 1);
		}
	}

	for (const auto& line : completedLines) {
		forwardCapturedOutput(engineId, line);
	}
}

void flushStreamBuffer(uintptr_t engineId, bool isStderr) {
	std::string pending;
	{
		std::lock_guard<std::mutex> lock(g_outputCallbacksMutex);
		auto& buffers = isStderr ? g_stderrBuffers : g_stdoutBuffers;
		auto it = buffers.find(engineId);
		if (it != buffers.end()) {
			pending = std::move(it->second);
			it->second.clear();
		}
	}

	if (!pending.empty()) {
		if (!pending.empty() && pending.back() == '\r') {
			pending.pop_back();
		}
		forwardCapturedOutput(engineId, pending);
	}
}

void clearOutputState(uintptr_t engineId) {
	std::lock_guard<std::mutex> lock(g_outputCallbacksMutex);
	g_outputCallbacks.erase(engineId);
	g_stdoutBuffers.erase(engineId);
	g_stderrBuffers.erase(engineId);
}
} // anonymous namespace

// camelCase -> snake_case conversion so module function names are also exposed in pythonic form.
//
// Algorithm: insert an underscore before an uppercase letter and lowercase it; never
// insert before the first character; a run of consecutive uppercase letters (e.g. URL,
// HTTP) is treated as one unit, with the underscore inserted only before the last
// uppercase letter of the run (parseURL -> parse_url, getHTTP -> get_http).
//
// Lives in the wingman::python namespace (not anonymous) so unit tests can call it
// directly, but is defined only in this translation unit and kept out of the public
// header to avoid polluting the public API.
std::string camelToSnake(const std::string& camel) {
	if (camel.empty()) return {};

	std::string out;
	out.reserve(camel.size() + 4); // reserve a little room for underscores

	for (size_t i = 0; i < camel.size(); ++i) {
		const char c = camel[i];
		const bool isUpper = c >= 'A' && c <= 'Z';

		if (isUpper && i > 0) {
			const char prev = camel[i - 1];
			const bool prevIsLower = prev >= 'a' && prev <= 'z';
			const bool prevIsUnderscore = prev == '_';
			// whether the character after the current one is lowercase (marks the end of a consecutive-uppercase run, e.g. the L in URL)
			const bool nextIsLower = (i + 1 < camel.size()) &&
			                        (camel[i + 1] >= 'a' && camel[i + 1] <= 'z');

			// Insert an underscore when:
			//  - the previous character is a (lowercase) letter: before the F in getForeground
			//  - the previous character is an underscore: avoid double underscores
			//  - before the last uppercase letter of a consecutive-uppercase run: before the L in parseURL
			if (prevIsLower) {
				out.push_back('_');
			} else if (prevIsUnderscore) {
				// uppercase right after an existing underscore: no extra underscore
			} else if (nextIsLower) {
				// previous is also uppercase and next is lowercase -> boundary of a consecutive-uppercase run
				out.push_back('_');
			}
		}

		out.push_back(static_cast<char>(tolower(static_cast<unsigned char>(c))));
	}

	return out;
}

PythonScriptEngine::PythonScriptEngine() = default;

PythonScriptEngine::~PythonScriptEngine() {
	shutdown();
}

bool PythonScriptEngine::initialize(const script::EngineConfig& config) {
	if (initialized_) return true;

	try {
		// Initialize the CPython interpreter on first use
		if (!g_interpreterInitialized) {
			Py_Initialize();
			g_interpreterInitialized = true;
			ownsInterpreter_ = true;
			// The calling thread holds the GIL when Py_Initialize returns. It must be
			// released here: otherwise the initializing thread would hold the GIL
			// forever, and any other thread (the ScriptManager script execution
			// thread) would deadlock the moment it touched the engine. From here on,
			// every C-API section is bracketed by a gil_scoped_acquire_simple
			// (PyGILState_Ensure/Release) pair.
			PyEval_SaveThread();
		}

		// Ensure the current thread holds the GIL
		py::gil_scoped_acquire_simple gil;

		// Create an isolated globals dict
		globals_ = py::dict();
		// Import builtins so basic functions are available
		globals_["__builtins__"] = py::module_::import("builtins");

		// Create the main module namespace
		mainModule_ = py::module_::import("__main__");

		// Set environment variables (before sandboxing, because the os module is needed)
		if (!config.sandboxed) {
			for (const auto& [k, v] : config.env) {
				py::module_::import("os").attr("environ")[py::str(k)] = py::str(v);
			}
		}

		if (config.sandboxed) {
			applySandbox(config);
		}

		// Create the root Wingman package up front so every registered module
		// lives under a single public namespace: wingman.<module>.
		py::module_ types = py::module_::import("types");
		py::module_ sys = py::module_::import("sys");
		py::dict sysModules = sys.attr("modules").cast<py::dict>();
		py::object wingmanModule = types.attr("ModuleType")("wingman");
		wingmanModule.attr("__path__") = py::list();
		sysModules["wingman"] = wingmanModule;
		globals_["wingman"] = wingmanModule;

		initialized_ = true;
		if (outputCallback_) {
			installOutputCapture();
		}
		return true;
	} catch (const py::error_already_set& e) {
		lastError_ = e.what();
		return false;
	}
}

void PythonScriptEngine::shutdown() {
	if (!initialized_) return;

	try {
		py::gil_scoped_acquire_simple gil;
		flushOutputCapture();
		py::module_ sys = py::module_::import("sys");
		if (previousStdout_ && !previousStdout_.is_none()) {
			sys.attr("stdout") = previousStdout_;
		}
		if (previousStderr_ && !previousStderr_.is_none()) {
			sys.attr("stderr") = previousStderr_;
		}
		stdoutProxy_ = py::object();
		stderrProxy_ = py::object();
		previousStdout_ = py::object();
		previousStderr_ = py::object();
		// Reset to null objects (not empty dicts): member destruction needs the GIL
		// for its dec_ref, but destruction happens after shutdown returns (GIL already
		// released) — destructing a null handle never touches the C-API
		globals_ = py::object();
		mainModule_ = py::module_();
	} catch (...) {
		// Ignore exceptions during shutdown
	}

	clearOutputState(reinterpret_cast<uintptr_t>(this));

	// Note: Event subscriptions with Python callbacks will become invalid
	// They will be safely skipped during event dispatch due to exception handling
	// The EventHub cleanup is NOT called here to avoid affecting other scripts
	// Clear FSM global state
	script::modules::cleanupFsmModule();
	// Cancel timers created by this script (callbacks hold engine-owned callables)
	script::modules::cleanupTimerModule();

	// Note: Py_Finalize() is deliberately not called, since other Python objects may
	// still be alive; CPython cleans up at process exit
	initialized_ = false;
}

bool PythonScriptEngine::executeFile(const std::string& path) {
	if (!initialized_) return false;

	try {
		py::gil_scoped_acquire_simple gil;

		// Read the file contents
		std::ifstream file(path);
		if (!file.is_open()) {
			lastError_ = "Cannot open file: " + path;
			return false;
		}
		std::string code((std::istreambuf_iterator<char>(file)),
		                  std::istreambuf_iterator<char>());

		// Execute in the isolated globals
		py::eval<py::eval_statements>(code, globals_);
		flushOutputCapture();
		return true;
	} catch (const py::error_already_set& e) {
		flushOutputCapture();
		lastError_ = e.what();
		return false;
	}
}

bool PythonScriptEngine::executeString(const std::string& code) {
	if (!initialized_) return false;

	try {
		py::gil_scoped_acquire_simple gil;
		py::eval<py::eval_statements>(code, globals_);
		flushOutputCapture();
		return true;
	} catch (const py::error_already_set& e) {
		flushOutputCapture();
		lastError_ = e.what();
		return false;
	}
}

bool PythonScriptEngine::callFunction(const std::string& name,
                                      const std::vector<script::ScriptValue>& args,
                                      script::ScriptValue& result) {
	if (!initialized_) return false;

	try {
		py::gil_scoped_acquire_simple gil;

		// Look up the function in globals
		if (!globals_.contains(name.c_str())) {
			lastError_ = "Function not found: " + name;
			return false;
		}

		py::object func = globals_[name.c_str()];
		if (!py::isinstance<py::function>(func)) {
			lastError_ = name + " is not a function";
			return false;
		}

		// Build the argument tuple
		py::tuple pyArgs(args.size());
		for (size_t i = 0; i < args.size(); ++i) {
			pyArgs[i] = toPythonObject(args[i]);
		}

		// Call it (unpacking the tuple)
		py::object pyResult = func(*pyArgs);
		flushOutputCapture();
		result = toScriptValue(pyResult);
		return true;
	} catch (const py::error_already_set& e) {
		flushOutputCapture();
		lastError_ = e.what();
		return false;
	}
}

void PythonScriptEngine::registerModule(const script::ModuleDescriptor& module) {
	if (!initialized_) return;

	try {
		py::gil_scoped_acquire_simple gil;

		py::module_ types = py::module_::import("types");
		py::module_ sys = py::module_::import("sys");
		py::dict sysModules = sys.attr("modules").cast<py::dict>();

		py::object wingmanModule;
		if (sysModules.contains("wingman")) {
			wingmanModule = sysModules["wingman"];
		} else {
			wingmanModule = types.attr("ModuleType")("wingman");
			wingmanModule.attr("__path__") = py::list();
			sysModules["wingman"] = wingmanModule;
			globals_["wingman"] = wingmanModule;
		}

		const std::string fullName = "wingman." + module.name;
		py::object moduleObject = types.attr("ModuleType")(fullName);

		for (const auto& fn : module.functions) {
			// Factory that wraps a ScriptFunction as a Python callable:
			// one shared wrapping body builds a py::cpp_function for each of the two
			// attribute names, camelCase (original name, for compatibility) and
			// snake_case (pythonic).
			auto makeCallable = [&fn]() -> py::cpp_function {
				script::ScriptFunction funcCopy = fn.func;
				return py::cpp_function(
					[funcCopy = std::move(funcCopy)](py::args args) -> py::object {
						std::vector<script::ScriptValue> svArgs;
						svArgs.reserve(args.size());
						for (py::ssize_t i = 0; i < args.size(); ++i) {
							svArgs.push_back(toScriptValue(args[i].cast<py::object>()));
						}

						script::ScriptValue result;
						try {
							result = funcCopy(svArgs);
						} catch (const std::exception& e) {
							PyErr_SetString(PyExc_RuntimeError, e.what());
							throw py::error_already_set();
						}

						return toPythonObject(result);
					}
				);
			};

			// Keep the original camelCase name (compatibility with existing scripts and consistency with Lua)
			moduleObject.attr(fn.name.c_str()) = makeCallable();

			// Also register a snake_case alias (PEP 8 pythonic style)
			const std::string snakeName = camelToSnake(fn.name);
			if (!snakeName.empty() && snakeName != fn.name) {
				moduleObject.attr(snakeName.c_str()) = makeCallable();
			}
		}

		wingmanModule.attr(module.name.c_str()) = moduleObject;
		sysModules[fullName.c_str()] = moduleObject;

	} catch (const py::error_already_set& e) {
		lastError_ = e.what();
		std::cerr << "Python registerModule error: " << e.what() << "\n";
	}
}

void PythonScriptEngine::setGlobal(const std::string& name, const script::ScriptValue& value) {
	if (!initialized_) return;
	py::gil_scoped_acquire_simple gil;
	globals_[name.c_str()] = toPythonObject(value);
}

script::ScriptValue PythonScriptEngine::getGlobal(const std::string& name) {
	if (!initialized_) return script::ScriptValue::null();
	py::gil_scoped_acquire_simple gil;
	if (!globals_.contains(name.c_str())) {
		return script::ScriptValue::null();
	}
	return toScriptValue(globals_[name.c_str()].cast<py::object>());
}

std::string PythonScriptEngine::getLastError() const {
	return lastError_;
}

std::string PythonScriptEngine::getLanguageName() const {
	return "python";
}

std::vector<std::string> PythonScriptEngine::getSupportedExtensions() const {
	return {".py"};
}

void PythonScriptEngine::enableSandbox(const script::EngineConfig& config) {
	sandboxed_ = true;
	applySandbox(config);
}

void PythonScriptEngine::disableSandbox() {
	if (!initialized_) return;
	// Restore the full builtins
	py::gil_scoped_acquire_simple gil;
	globals_["__builtins__"] = py::module_::import("builtins");
	sandboxed_ = false;
}

void PythonScriptEngine::setOutputCallback(const std::function<void(const std::string&)>& callback) {
	if (initialized_ && !callback && outputCallback_) {
		py::gil_scoped_acquire_simple gil;
		flushOutputCapture();
		py::module_ sys = py::module_::import("sys");
		if (previousStdout_ && !previousStdout_.is_none()) {
			sys.attr("stdout") = previousStdout_;
		}
		if (previousStderr_ && !previousStderr_.is_none()) {
			sys.attr("stderr") = previousStderr_;
		}
		stdoutProxy_ = py::object();
		stderrProxy_ = py::object();
		previousStdout_ = py::object();
		previousStderr_ = py::object();
	}

	outputCallback_ = callback;
	const auto engineId = reinterpret_cast<uintptr_t>(this);
	{
		std::lock_guard<std::mutex> lock(g_outputCallbacksMutex);
		if (outputCallback_) {
			g_outputCallbacks[engineId] = outputCallback_;
		} else {
			g_outputCallbacks.erase(engineId);
		}
	}

	if (!initialized_) return;
	py::gil_scoped_acquire_simple gil;
	if (outputCallback_) {
		installOutputCapture();
	}
}

void PythonScriptEngine::installOutputCapture() {
	if (!initialized_) return;

	const auto engineId = reinterpret_cast<uintptr_t>(this);
	py::module_ types = py::module_::import("types");
	py::module_ sys = py::module_::import("sys");

	if (!previousStdout_ || previousStdout_.is_none()) {
		previousStdout_ = sys.attr("stdout");
	}
	if (!previousStderr_ || previousStderr_.is_none()) {
		previousStderr_ = sys.attr("stderr");
	}

	auto makeProxy = [&](const char* streamName, bool isStderr) {
		py::object proxy = types.attr("SimpleNamespace")();
		proxy.attr("encoding") = py::str("utf-8");
		proxy.attr("closed") = py::bool_(false);
		proxy.attr("isatty") = py::cpp_function([]() { return false; });
		proxy.attr("flush") = py::cpp_function([engineId, isStderr]() {
			flushStreamBuffer(engineId, isStderr);
		});
		proxy.attr("write") = py::cpp_function([engineId, isStderr](const py::object& data) -> py::int_ {
			py::str textObject = py::str(data);
			std::string text = textObject.cast<std::string>();
			captureStreamWrite(engineId, isStderr, text);
			return py::int_(text.size());
		});
		proxy.attr("writelines") = py::cpp_function([engineId, isStderr](const py::iterable& lines) {
			for (const auto& line : lines) {
				captureStreamWrite(engineId, isStderr, py::str(line).cast<std::string>());
			}
		});
		proxy.attr("name") = py::str(streamName);
		return proxy;
	};

	stdoutProxy_ = makeProxy("wingman.stdout", false);
	stderrProxy_ = makeProxy("wingman.stderr", true);
	sys.attr("stdout") = stdoutProxy_;
	sys.attr("stderr") = stderrProxy_;
}

void PythonScriptEngine::flushOutputCapture() {
	const auto engineId = reinterpret_cast<uintptr_t>(this);
	flushStreamBuffer(engineId, false);
	flushStreamBuffer(engineId, true);
}

void PythonScriptEngine::applySandbox(const script::EngineConfig& config) {
	// Guard on globals_ being ready rather than initialized_: initialize() calls this
	// function before setting initialized_, so the old guard silently skipped sandboxing
	// on every initialization (first caught by python_engine_tests)
	if (!globals_.ptr()) return;

	py::gil_scoped_acquire_simple gil;

	// Create a restricted set of builtins
	py::dict safeBuiltins;
	py::module_ builtins = py::module_::import("builtins");

	// Keep only the safe builtins
	const char* safeNames[] = {
		"print", "len", "range", "int", "float", "str", "bool",
		"list", "dict", "tuple", "set", "type", "isinstance",
		"abs", "min", "max", "sum", "round", "enumerate",
		"zip", "map", "filter", "sorted", "reversed",
		"None", "True", "False", "Exception", "ValueError",
		"TypeError", "RuntimeError", "KeyError", "IndexError",
		"ImportError",
		nullptr
	};

	for (int i = 0; safeNames[i]; ++i) {
		const char* name = safeNames[i];
		// Cannot use builtins.contains(name): pybind11's contains calls
		// obj.__contains__, and a module lacks that attribute, raising AttributeError
		if (py::hasattr(builtins, name)) {
			safeBuiltins[name] = builtins.attr(name);
		}
	}

	// __import__ is replaced with a controlled shim rather than disabled: docs and
	// examples uniformly use the `from wingman import <module>` idiom, and the wingman
	// module object is injected by initialize() into globals_ and sys.modules. Only
	// wingman and its submodules are allowed here; every other module name (including
	// the stdlib) fails explicitly, so no interpreter built-in capability is exposed.
	// GL holds a reference to the script globals for the lazy lookup — this function
	// runs before the wingman module is created, so capturing it here would yield an
	// empty key.
	{
		py::dict shimGlobals;
		shimGlobals["GL"] = globals_;
		// Whitelist the shim's builtins too: otherwise a script could reach the full
		// builtins via __import__.__globals__["__builtins__"] (exec injects the real
		// builtins module into globals that lack a __builtins__ entry)
		shimGlobals["__builtins__"] = safeBuiltins;
		py::exec(R"(
def __import__(name, globals=None, locals=None, fromlist=(), level=0):
    if name == "wingman" or name.startswith("wingman."):
        return GL["wingman"]
    raise ImportError("sandbox: module not allowed: " + str(name))
)", shimGlobals);
		safeBuiltins["__import__"] = shimGlobals["__import__"];
	}

	globals_["__builtins__"] = safeBuiltins;

	// Remove dangerous module aliases (prevents bypassing the shim)
	globals_["os"] = py::none();
	globals_["sys"] = py::none();
	globals_["subprocess"] = py::none();
	globals_["io"] = py::none();
	globals_["importlib"] = py::none();
}

// ========== self-registration ==========

namespace {
struct PythonEngineAutoRegistrar {
	PythonEngineAutoRegistrar() {
		script::ScriptEngineFactory::instance().registerEngine("python", []() {
			return std::make_unique<PythonScriptEngine>();
		});
	}
};
} // anonymous namespace

void registerPythonEngine() {
	static PythonEngineAutoRegistrar registrar;
}

} // namespace python
} // namespace wingman
