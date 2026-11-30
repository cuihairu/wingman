// Lua engine benchmark: script round-trips are the common path of workflow run()
// and task bodies; this measures three tiers — pure execution, cross-language
// function calls, and module dispatch after full module registration (kv glue
// end-to-end).
// Engine create/destroy cost is reported separately (a real overhead under
// ScriptManager's one-engine-per-script model).

#include "bench.hpp"

#include <wingman/lua/lua_script_engine.hpp>
#include <wingman/script/iscript_engine.hpp>
#include <wingman/script/module_registry.hpp>
#include <wingman/script/script_engine_factory.hpp>

#include <memory>
#include <string>
#include <vector>

using namespace wingman;
using wingman::bench::Bench;

int main() {
    lua::registerLuaEngine();
    Bench b("lua");

    b.header("engine lifecycle");
    b.run("create + initialize + shutdown", [] {
        auto engine = script::ScriptEngineFactory::instance().createEngine("lua");
        engine->initialize();
        engine->shutdown();
    }, 200);

    auto engine = script::ScriptEngineFactory::instance().createEngine("lua");
    engine->initialize();

    b.header("pure script execution");
    b.run("executeString return 1+1", [&] {
        engine->executeString("return 1 + 1");
    }, 20000);

    engine->executeString(
        "function bench_add(a, b, c) return a + b + c end");

    b.header("cross-language function calls");
    script::ScriptValue result;
    b.run("callFunction bench_add(3 args)", [&] {
        engine->callFunction("bench_add",
            {script::ScriptValue::fromInt(1), script::ScriptValue::fromInt(2),
             script::ScriptValue::fromInt(3)}, result);
    }, 20000);

    b.header("module glue end-to-end (after full module registration)");
    script::modules::registerAllModules(*engine);
    b.run("wingman.kv.set via executeString", [&] {
        engine->executeString("wingman.kv.set('bench_key', 'bench_value')");
    }, 5000);
    b.run("wingman.kv.get via executeString", [&] {
        engine->executeString("wingman.kv.get('bench_key')");
    }, 5000);

    engine->shutdown();
    std::cout << "\ndone\n";
    return 0;
}
