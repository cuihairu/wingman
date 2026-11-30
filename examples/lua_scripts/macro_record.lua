-- Wingman macro recording example
-- Demonstrates how to record and replay an operation sequence (singleton functional API)

local wingman = require("wingman")

print("=== Macro Recording Example ===")

print("Recording will start in 3 seconds...")
print("Perform the operations you want to record")
wingman.util.sleep(3000)

-- Start recording
wingman.macro.start()
print("Recording... press F10 to stop")

-- Wait for the user to stop it
wingman.util.sleep(10000)  -- record for 10 seconds

-- Stop recording
wingman.macro.stop()
print(string.format("Recording finished! %d events captured", wingman.macro.getEventCount()))

-- Save as a Lua script
local luaPath = "scripts/recorded/auto_playback.lua"
if wingman.macro.saveToLua(luaPath) then
    print(string.format("Saved to: %s", luaPath))
end

-- Save as JSON
local jsonPath = "scripts/recorded/macro.json"
if wingman.macro.saveToJSON(jsonPath) then
    print(string.format("Saved to: %s", jsonPath))
end

-- Replay the recorded macro
print("\nPreparing playback...")
wingman.util.sleep(2000)

print("Playing back...")
wingman.macro.playback(100, 1)  -- 100% speed, play once

print("Playback finished!")

print("=== Done ===")