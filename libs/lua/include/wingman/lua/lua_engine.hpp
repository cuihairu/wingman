#pragma once

#include <string>
#include <memory>
#include <functional>
#include <sol/sol.hpp>

namespace wingman::lua {

// ========== Lua engine ==========

class LuaEngine {
public:
    LuaEngine();
    ~LuaEngine();

    // Non-copyable
    LuaEngine(const LuaEngine&) = delete;
    LuaEngine& operator=(const LuaEngine&) = delete;

    // Initialize
    bool initialize();
    void shutdown();

    // Get the Lua state
    sol::state& getState() { return lua_; }
    const sol::state& getState() const { return lua_; }

    // Execute scripts
    bool executeFile(const std::string& path);
    bool executeString(const std::string& code);
    bool executeBuffer(const char* buffer, size_t size, const std::string& name = "buffer");

    // Load a module
    bool loadModule(const std::string& name, const std::string& path);

    // Register a C function
    using LuaCFunction = sol::protected_function;
    void registerFunction(const std::string& name, sol::function func);

    // Set a global variable
    void setGlobal(const std::string& name, const std::string& value);
    void setGlobal(const std::string& name, int value);
    void setGlobal(const std::string& name, double value);

    // Callback registration
    using LuaCallback = std::function<void(const std::string&)>;
    void setErrorCallback(LuaCallback callback) { errorCallback_ = std::move(callback); }

    // Template helper: set a global variable of any type
    template<typename T>
    void setGlobal(const std::string& name, T&& value) {
        lua_[name] = std::forward<T>(value);
    }

    // Template helper: register a function of any type
    template<typename F>
    void registerFunction(const std::string& name, F&& func) {
        lua_.set_function(name, std::forward<F>(func));
    }

private:
    sol::state lua_;
    LuaCallback errorCallback_;
};

// ========== Script manager ==========

class ScriptManager {
public:
    struct ScriptInfo {
        std::string id;
        std::string path;
        enum class Status { Unknown, Loaded, Running, Paused, Stopped, Error };
        Status status = Status::Unknown;
        std::string error;
        int64_t uptime = 0;
    };

    ScriptManager();
    ~ScriptManager();

    // Non-copyable
    ScriptManager(const ScriptManager&) = delete;
    ScriptManager& operator=(const ScriptManager&) = delete;

    // Load scripts
    std::string loadScript(const std::string& path);
    bool unloadScript(const std::string& id);

    // Execution control
    bool startScript(const std::string& id);
    bool pauseScript(const std::string& id);
    bool resumeScript(const std::string& id);
    bool stopScript(const std::string& id);

    // Queries
    std::vector<ScriptInfo> listScripts() const;
    ScriptInfo getScriptInfo(const std::string& id) const;

    // Output callback
    using OutputCallback = std::function<void(const std::string& scriptId, const std::string& output)>;
    void setOutputCallback(OutputCallback callback) { outputCallback_ = std::move(callback); }

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
    OutputCallback outputCallback_;
};

} // namespace wingman::lua
