#pragma once

#include "wingman/script/iscript_engine.hpp"
#include <pybind11/pybind11.h>
#include <functional>
#include <string>
#include <vector>

namespace py = pybind11;

namespace wingman {
namespace python {

// IScriptEngine implemented in Python (embedded CPython + pybind11)
class PythonScriptEngine : public script::IScriptEngine {
public:
	PythonScriptEngine();
	~PythonScriptEngine() override;

	// IScriptEngine interface
	bool initialize(const script::EngineConfig& config = {}) override;
	void shutdown() override;

	bool executeFile(const std::string& path) override;
	bool executeString(const std::string& code) override;

	bool callFunction(const std::string& name,
	                  const std::vector<script::ScriptValue>& args,
	                  script::ScriptValue& result) override;

	void registerModule(const script::ModuleDescriptor& module) override;

	void setGlobal(const std::string& name, const script::ScriptValue& value) override;
	script::ScriptValue getGlobal(const std::string& name) override;

	std::string getLastError() const override;
	std::string getLanguageName() const override;
	std::vector<std::string> getSupportedExtensions() const override;

	void enableSandbox(const script::EngineConfig& config) override;
	void disableSandbox() override;
	void setOutputCallback(const std::function<void(const std::string&)>& callback) override;

	// Python-specific access
	py::module_& mainModule() { return mainModule_; }

private:
	py::module_ mainModule_;
	// Must be py::object, not py::dict: pybind11's py::dict default
	// constructor calls PyDict_New (which requires a ready interpreter), so
	// as a member it would touch the C-API the moment the engine object is
	// constructed - if the first engine is constructed before
	// initialize()/Py_Initialize, the whole process fatal-aborts (caught on
	// the first core_tests run). The real dict is assigned in initialize().
	py::object globals_;
	std::string lastError_;
	bool initialized_ = false;
	bool sandboxed_ = false;

	// Whether this instance initializes CPython (the first engine owns init and shutdown)
	bool ownsInterpreter_ = false;
	std::function<void(const std::string&)> outputCallback_;
	py::object stdoutProxy_;
	py::object stderrProxy_;
	py::object previousStdout_;
	py::object previousStderr_;

	void applySandbox(const script::EngineConfig& config);
	void installOutputCapture();
	void flushOutputCapture();
};

// Self-registers with ScriptEngineFactory
void registerPythonEngine();

} // namespace python
} // namespace wingman
