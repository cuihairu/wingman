-- Wingman Hello World example
-- Demonstrates basic API usage

local wingman = require("wingman")

print("=== Wingman Hello World ===")

-- Get screen size
local width = wingman.screen.getScreenWidth()
local height = wingman.screen.getScreenHeight()
print(string.format("Screen size: %dx%d", width, height))

-- Get foreground window title
local hwnd = wingman.window.getForeground()
if hwnd and hwnd ~= 0 then
    local title = wingman.window.getTitle(hwnd)
    print(string.format("Foreground window: %s", title))
end

-- Find a process (returns array: result[1]=PID or nil, result[2]=whether found)
local result = wingman.process.find("chrome.exe")
if result[2] then
    print(string.format("Chrome process PID: %d", result[1]))
else
    print("Chrome is not running")
end

print("=== Done ===")
