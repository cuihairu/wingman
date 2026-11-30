/**
 * PythonScriptEngine basic lifecycle tests (real embedded CPython).
 *
 * core_tests already covers ScriptManager driving .py scripts with stdout/stderr routed
 * to output callbacks; these tests cover the engine itself: factory registration,
 * execution, callFunction argument/return-value marshaling, globals read/write, error
 * reporting, and sandbox import blocking. As in the Lua engine tests, the interpreter
 * is not mocked and real code runs.
 */
#include <gtest/gtest.h>
#include <pybind11/embed.h>
#include <chrono>
#include <fstream>
#include <future>
#include <memory>

#include "wingman/python/python_script_engine.hpp"
#include "wingman/script/script_engine_factory.hpp"

namespace py = pybind11;
using wingman::script::EngineConfig;
using wingman::script::ModuleDescriptor;
using wingman::script::ScriptEngineFactory;
using wingman::script::ScriptValue;
using wingman::python::PythonScriptEngine;

namespace {

// Process-wide interpreter: started only once per executable. Py_Initialize inside
// engine.initialize is idempotent for an already initialized interpreter. In pybind11 3.0
// the GIL is already released when scoped_interpreter construction completes (verified:
// calling PyEval_SaveThread afterwards is fatal), so the engine contract that the calling
// thread holds no GIL after public methods return holds naturally; the worker-thread tests
// (PythonThreadingTest) rely on this.
class PythonInterpreterEnvironment : public ::testing::Environment {
public:
	void SetUp() override {
		interpreter_ = std::make_unique<py::scoped_interpreter>();
	}
	void TearDown() override {
		if (interpreter_) {
			// Py_Finalize requires the calling thread to hold the GIL: reacquire before destruction.
			// After finalize the interpreter is dead, so do not PyGILState_Release again --
			// deliberately leave the acquisition unmatched; the process exits right after.
			PyGILState_STATE state = PyGILState_Ensure();
			(void)state;
			interpreter_.reset();
		}
	}

private:
	std::unique_ptr<py::scoped_interpreter> interpreter_;
};

class PythonEngineTest : public ::testing::Test {
protected:
	void SetUp() override {
		wingman::python::registerPythonEngine();
		auto created = ScriptEngineFactory::instance().createEngine("python");
		ASSERT_NE(created, nullptr);
		engine_ = std::unique_ptr<PythonScriptEngine>(
			static_cast<PythonScriptEngine*>(created.release()));
		ASSERT_TRUE(engine_->initialize(EngineConfig{}));
	}

	void TearDown() override {
		if (engine_) {
			engine_->shutdown();
		}
	}

	std::unique_ptr<PythonScriptEngine> engine_;
};

} // namespace

// ========== Metadata ==========

TEST_F(PythonEngineTest, LanguageMetadata) {
	EXPECT_EQ(engine_->getLanguageName(), "python");
	const auto exts = engine_->getSupportedExtensions();
	ASSERT_EQ(exts.size(), 1u);
	EXPECT_EQ(exts[0], ".py");
}

// ========== Execution ==========

TEST_F(PythonEngineTest, ExecuteStringRunsCode) {
	EXPECT_TRUE(engine_->executeString("value = 6 * 7"));
	EXPECT_TRUE(engine_->getLastError().empty());
}

TEST_F(PythonEngineTest, SyntaxErrorReportsFalseAndLastError) {
	EXPECT_FALSE(engine_->executeString("def broken(:\n    pass"));
	EXPECT_FALSE(engine_->getLastError().empty());
	// The engine remains usable after an error (no crash, no poisoned state)
	EXPECT_TRUE(engine_->executeString("ok = True"));
}

TEST_F(PythonEngineTest, GlobalsRoundTrip) {
	ScriptValue in = ScriptValue::fromString("hello");
	engine_->setGlobal("greeting", in);

	auto out = engine_->getGlobal("greeting");
	EXPECT_TRUE(out.isString());
	EXPECT_EQ(out.strVal, "hello");

	// Update globals from the script, then read them back on the C++ side
	EXPECT_TRUE(engine_->executeString("greeting = greeting + ' world'"));
	auto updated = engine_->getGlobal("greeting");
	EXPECT_EQ(updated.strVal, "hello world");

	// A missing global returns null instead of raising an error
	EXPECT_TRUE(engine_->getGlobal("no_such_global").isNull());
}

// ========== Function calls (arguments and return values go through the full marshal path) ==========

TEST_F(PythonEngineTest, CallFunctionScalars) {
	ASSERT_TRUE(engine_->executeString("def add(a, b):\n    return a + b\n"));

	ScriptValue result;
	ASSERT_TRUE(engine_->callFunction("add", {ScriptValue::fromInt(20), ScriptValue::fromInt(3)}, result));
	EXPECT_TRUE(result.isInt());
	EXPECT_EQ(result.intVal, 23);
}

TEST_F(PythonEngineTest, CallFunctionContainerRoundTrip) {
	ASSERT_TRUE(engine_->executeString(
		"def describe(items):\n"
		"    return {'count': len(items), 'first': items[0], 'tags': [str(i) for i in items]}\n"));

	ScriptValue arg = ScriptValue::fromArray(
		{ScriptValue::fromInt(1), ScriptValue::fromInt(2), ScriptValue::fromInt(3)});
	ScriptValue result;
	ASSERT_TRUE(engine_->callFunction("describe", {arg}, result));

	ASSERT_TRUE(result.isObject());
	EXPECT_EQ(result.get("count")->intVal, 3);
	EXPECT_EQ(result.get("first")->intVal, 1);
	ASSERT_TRUE(result.get("tags")->isArray());
	EXPECT_EQ(result.get("tags")->arrayVal[2].strVal, "3");
}

TEST_F(PythonEngineTest, CallFunctionMissingReportsError) {
	ScriptValue result;
	EXPECT_FALSE(engine_->callFunction("no_such_function", {}, result));
	EXPECT_NE(engine_->getLastError().find("Function not found"), std::string::npos);
}

TEST_F(PythonEngineTest, CallFunctionPythonExceptionReportsError) {
	ASSERT_TRUE(engine_->executeString("def explode():\n    raise RuntimeError('kaput')\n"));

	ScriptValue result;
	EXPECT_FALSE(engine_->callFunction("explode", {}, result));
	EXPECT_FALSE(engine_->getLastError().empty());
}

// ========== Sandbox ==========

// Diagnostic and behavioral lock: a sandboxed engine's __builtins__ must be a
// whitelist dict (getGlobal goes through toScriptValue: dict -> Object; a full
// builtins module would yield Null).
TEST(PythonSandboxTest, SandboxedBuiltinsExposeWhitelistOnly) {
	PythonScriptEngine engine;
	EngineConfig cfg;
	cfg.sandboxed = true;
	ASSERT_TRUE(engine.initialize(cfg));

	auto bi = engine.getGlobal("__builtins__");
	ASSERT_TRUE(bi.isObject()) << "__builtins__ is not a whitelist dict -- sandboxing did not take effect";
	// __import__ is replaced by a controlled shim rather than removed: docs and
	// examples consistently use `from wingman import <module>`, and the shim only
	// allows wingman (see SandboxedFromWingmanImportResolvesToGlobalTable).
	EXPECT_NE(bi.get("__import__"), nullptr);
	EXPECT_EQ(bi.get("open"), nullptr);
	EXPECT_NE(bi.get("len"), nullptr);
	EXPECT_NE(bi.get("print"), nullptr);
}

TEST(PythonSandboxTest, SandboxedFromWingmanImportResolvesToGlobalTable) {
	PythonScriptEngine engine;
	EngineConfig cfg;
	cfg.sandboxed = true;
	ASSERT_TRUE(engine.initialize(cfg));

	// This sandbox test binary has no real module registrations, so attach a minimal util module
	ModuleDescriptor mod;
	mod.name = "util";
	mod.functions.push_back(
	    {"getTime",
	     [](const std::vector<ScriptValue>&) {
		     ScriptValue v;
		     v.type = ScriptValue::Type::Int;
		     v.intVal = 12345;
		     return v;
	     },
	     "() -> int"});
	engine.registerModule(mod);

	// The idiom `from wingman import <module>` must resolve to the same module object
	// injected into globals_ by initialize().
	ASSERT_TRUE(engine.executeString("from wingman import util"));
	ASSERT_TRUE(engine.executeString("same = util is wingman.util"));
	EXPECT_TRUE(engine.getGlobal("same").boolVal);
	// Module functions resolved through the shim must actually be callable
	ASSERT_TRUE(engine.executeString("now = util.getTime()"));
	EXPECT_EQ(engine.getGlobal("now").intVal, int64_t(12345));
}

TEST(PythonSandboxTest, SandboxedDottedWingmanImportResolves) {
	PythonScriptEngine engine;
	EngineConfig cfg;
	cfg.sandboxed = true;
	ASSERT_TRUE(engine.initialize(cfg));

	ModuleDescriptor mod;
	mod.name = "orchestration";
	engine.registerModule(mod);

	ASSERT_TRUE(engine.executeString("import wingman.orchestration as orch"));
	ASSERT_TRUE(engine.executeString("same = orch is wingman.orchestration"));
	EXPECT_TRUE(engine.getGlobal("same").boolVal);
}

TEST(PythonSandboxTest, SandboxedImportRejectsNonWingmanModules) {
	PythonScriptEngine engine;
	EngineConfig cfg;
	cfg.sandboxed = true;
	ASSERT_TRUE(engine.initialize(cfg));

	// stdlib and any third-party modules are always rejected, with the module name in the error
	EXPECT_FALSE(engine.executeString("import json"));
	EXPECT_NE(engine.getLastError().find("sandbox: module not allowed: json"),
	          std::string::npos);
	EXPECT_FALSE(engine.executeString("import subprocess"));
	EXPECT_NE(engine.getLastError().find("sandbox: module not allowed: subprocess"),
	          std::string::npos);
}

TEST(PythonSandboxTest, SandboxedEngineBlocksImportAndDangerousBuiltins) {
	PythonScriptEngine engine;
	EngineConfig cfg;
	cfg.sandboxed = true;
	ASSERT_TRUE(engine.initialize(cfg));

	// Whitelisted builtins such as print/len remain available
	EXPECT_TRUE(engine.executeString("safe = len('abc')"));
	auto safe = engine.getGlobal("safe");
	EXPECT_EQ(safe.intVal, 3);

	// import is rejected by the shim: non-wingman modules fail explicitly
	EXPECT_FALSE(engine.executeString("import os"));
	EXPECT_NE(engine.getLastError().find("sandbox: module not allowed: os"),
	          std::string::npos);

	// open is not on the whitelist
	EXPECT_FALSE(engine.executeString("f = open('/etc/passwd')"));
}

TEST(PythonSandboxTest, SandboxedEngineCannotImportOsSoEnvUnreachable) {
	PythonScriptEngine engine;
	EngineConfig cfg;
	cfg.sandboxed = true;
	cfg.env["WINGMAN_TEST_MARKER"] = "leaked";
	ASSERT_TRUE(engine.initialize(cfg));

	// In the sandbox import only allows wingman (everything else is rejected by the
	// shim), and the env injection branch is skipped, so scripts have no path to os.environ.
	EXPECT_FALSE(engine.executeString("import os"));
}

TEST(PythonEnvTest, NonSandboxedEngineInjectsEnv) {
	PythonScriptEngine engine;
	EngineConfig cfg;
	cfg.env["WINGMAN_TEST_MARKER"] = "present";
	ASSERT_TRUE(engine.initialize(cfg));

	EXPECT_TRUE(engine.executeString("import os"));
	EXPECT_TRUE(engine.executeString("marker = os.environ.get('WINGMAN_TEST_MARKER', '')"));
	auto marker = engine.getGlobal("marker");
	EXPECT_EQ(marker.strVal, "present");
}

// ========== Lifecycle ==========

TEST(PythonLifecycleTest, CallAfterShutdownIsSafeNoop) {
	auto engine = std::make_unique<PythonScriptEngine>();
	ASSERT_TRUE(engine->initialize(EngineConfig{}));
	engine->shutdown();

	// Calls after shutdown must fail safely rather than segfault
	EXPECT_FALSE(engine->executeString("x = 1"));
	ScriptValue out;
	EXPECT_FALSE(engine->callFunction("f", {}, out));
	EXPECT_TRUE(engine->getGlobal("x").isNull());
	engine->shutdown();  // A second shutdown is idempotent
}

// ========== Multi-threaded execution (as used by ScriptManager) ==========
//
// Diagnostic anchor: whether the GIL is released after each main-thread call (PyGILState_Check)
TEST(PythonThreadingTest, DiagGilReleasedAfterEngineCalls) {
	PythonScriptEngine engine;
	ASSERT_TRUE(engine.initialize(EngineConfig{}));
	RecordProperty("gil_after_init", PyGILState_Check() ? "HELD" : "released");
	EXPECT_FALSE(PyGILState_Check()) << "main thread still holds the GIL after initialize()";

	EXPECT_TRUE(engine.executeString("diag = 1"));
	EXPECT_FALSE(PyGILState_Check()) << "main thread still holds the GIL after executeString()";
}

//
// ScriptManager runs executeFile/executeString on detached std::threads while
// engine initialization happens on the main thread -- pybind11's gil_scoped_acquire
// relies on a single global internals.tstate, so the cross-thread lock path must be
// exercised. Wrap the call in future+wait_for: a deadlock shows up as a timeout
// failure rather than hanging the whole test process.

namespace {
// Run fn on a worker thread and wait up to timeout seconds; ready=true means fn returned (no deadlock)
template <typename Fn>
bool runOnWorkerWithTimeout(Fn&& fn, std::chrono::seconds timeout) {
	// Deliberately leak the future: destroying a std::async future waits for its thread,
	// which would deadlock in a deadlock scenario; the test process exits immediately after.
	auto* fut = new std::future<std::invoke_result_t<Fn>>(
		std::async(std::launch::async, std::forward<Fn>(fn)));
	return fut->wait_for(timeout) == std::future_status::ready;
}
} // namespace

TEST(PythonThreadingTest, ExecuteStringOnWorkerThreadAfterMainInit) {
	PythonScriptEngine engine;
	ASSERT_TRUE(engine.initialize(EngineConfig{}));
	EXPECT_TRUE(engine.executeString("warm = 1"));  // Set up everything on the main thread first

	EXPECT_TRUE(runOnWorkerWithTimeout(
		[&] { return engine.executeString("value = 6 * 7"); },
		std::chrono::seconds(10)))
		<< "executeString deadlocked on the worker thread";
	EXPECT_EQ(engine.getGlobal("value").intVal, 42);
}

TEST(PythonThreadingTest, ExecuteFileOnWorkerThread) {
	PythonScriptEngine engine;
	ASSERT_TRUE(engine.initialize(EngineConfig{}));

	std::string path = std::string(::testing::TempDir()) + "threaded.py";
	{
		std::ofstream f(path);
		f << "result = 21 * 2\n";
	}

	EXPECT_TRUE(runOnWorkerWithTimeout(
		[&] { return engine.executeFile(path); },
		std::chrono::seconds(10)))
		<< "executeFile deadlocked on the worker thread";
	EXPECT_EQ(engine.getGlobal("result").intVal, 42);
}

TEST(PythonThreadingTest, CallFunctionOnWorkerThread) {
	PythonScriptEngine engine;
	ASSERT_TRUE(engine.initialize(EngineConfig{}));
	ASSERT_TRUE(engine.executeString("def scale(n):\n    return n * 3\n"));

	ScriptValue out;
	EXPECT_TRUE(runOnWorkerWithTimeout(
		[&] {
			ScriptValue r;
			bool ok = engine.callFunction("scale", {ScriptValue::fromInt(5)}, r);
			if (ok) out = r;
			return ok;
		},
		std::chrono::seconds(10)))
		<< "callFunction deadlocked on the worker thread";
	EXPECT_EQ(out.intVal, 15);
}

int main(int argc, char** argv) {
	::testing::InitGoogleTest(&argc, argv);
	::testing::AddGlobalTestEnvironment(new PythonInterpreterEnvironment());
	return RUN_ALL_TESTS();
}
