#pragma once

// Lua binding layer - exposes C++ APIs to Lua scripts

#include <lua.hpp>
#include <string>
#include <vector>

namespace wingman {
class ScriptManager;
}

namespace wingman::lua {

// Lua state management class
class LuaState {
public:
    LuaState();
    ~LuaState();

    // Get the raw Lua state
    lua_State* getState() { return L; }

    // Load and execute a script file
    bool doFile(const std::string& filepath);

    // Load and execute a script string
    bool doString(const std::string& code);

    // Register all APIs
    void registerAPIs();

    // Get the last error message
    std::string getLastError() const { return m_lastError; }

    // Set the ScriptManager instance (used by the script module)
    static void setScriptManager(wingman::ScriptManager* mgr);

private:
    lua_State* L;
    std::string m_lastError;

    // Report an error
    void reportError(int status);

    // Register individual modules
    void registerScreenModule();
    void registerInputModule();
    void registerWindowModule();
    void registerProcessModule();
    void registerSystemModule();
    void registerUtilModule();
    void registerPerformanceModule();
    void registerScriptModule();
    void registerSecurityModule();
    void registerGameProfileModule();
    void registerVisionModule();
    void registerSmartTriggerModule();
    void registerBehaviorTreeModule();
    void registerOcrModule();
    void registerConfigModule();
    void registerNodeModule();
    void registerVerificationModule();
    void registerQRCodeModule();
    void registerUIAutomationModule();
    void registerHumanModule();
    void registerDebuggerModule();
};

// === Lua C API binding functions ===

// Screen module
namespace screen {
    int capture(lua_State* L);
    int captureRegion(lua_State* L);
    int getPixel(lua_State* L);
    int findColor(lua_State* L);
    int findColors(lua_State* L);
    int getScreenWidth(lua_State* L);
    int getScreenHeight(lua_State* L);
    int findImage(lua_State* L);
}

// Input module
namespace input {
    int click(lua_State* L);
    int move(lua_State* L);
    int scroll(lua_State* L);
    int keyDown(lua_State* L);
    int keyUp(lua_State* L);
    int key(lua_State* L);
    int type(lua_State* L);
    int delay(lua_State* L);
    int randomDelay(lua_State* L);
}

// Window module
namespace window {
    int find(lua_State* L);
    int activate(lua_State* L);
    int getForeground(lua_State* L);
    int getTitle(lua_State* L);
    int getBounds(lua_State* L);
    int waitFor(lua_State* L);
}

// Process module
namespace process {
    int find(lua_State* L);
    int start(lua_State* L);
    int wait(lua_State* L);
    int terminate(lua_State* L);
    int exists(lua_State* L);
    int waitFor(lua_State* L);
}

// Util module
namespace util {
    int sleep(lua_State* L);
    int getTime(lua_State* L);
    int log(lua_State* L);
}

// Debugger module
namespace debugger {
    int debuggerStart(lua_State* L);
    int debuggerStop(lua_State* L);
    int debuggerSetBreakpoint(lua_State* L);
    int debuggerBreakHere(lua_State* L);
}

} // namespace wingman::lua
