-- Wingman script management example
-- Demonstrates the wingman.script module (a wrapper over the runtime's ScriptManager)

local wingman = require("wingman")

print("=== Wingman Script Management Example ===\n")

-- 1. Set environment variables (note: currently a global environment; the name parameter is kept for call-shape compatibility)
print("1. Set environment variables")
wingman.script.setEnv("main", "API_KEY", "your_api_key_here")
wingman.script.setEnv("main", "DEBUG", "true")
print("Environment variables set\n")

-- 2. Set configuration
print("2. Set script configuration")
wingman.script.setConfig("interval", "1000")
wingman.script.setConfig("maxRetries", "3")
print("Configuration saved\n")

-- 3. Enable hot reload
print("3. Enable hot reload")
wingman.script.setHotReload(true)
print("Hot reload enabled\n")

-- 4. List all scripts
print("4. Script list")
local scripts = wingman.script.list()
for i, info in ipairs(scripts) do
    print(string.format("  [%d] %s (%s)", i, info.name, info.state))
end
print()

-- 5. Script state
print("5. Script state query")
local state = wingman.script.getState("main")
print(string.format("Main script state: %s", state))

local running = wingman.script.isRunning("main")
print(string.format("Running: %s", tostring(running)))
print()

-- 6. Dynamically load a sub script
print("6. Dynamically load a sub script")
-- wingman.script.load("sub", "scripts/sub_script.lua", {
--     autoReload = false, sandboxed = false, timeoutMs = 5000
-- })
print()

print("=== Example finished ===")
print("Tip: wingman.script operates on the runtime's ScriptManager")
print("      In GUI/agent mode it can manage multiple scripts; in single-script CLI mode list() returns empty")