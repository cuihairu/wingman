-- Window control example
-- Demonstrates how to manipulate windows

local wingman = require("wingman")

print("=== Window Control Example ===")

-- List all windows
print("Enumerating windows...")
local windows = wingman.node.getWindows()
for i, w in ipairs(windows) do
    local mark = w.isForeground and " [foreground]" or ""
    print(string.format("  [%d] %s (HWND: %d)%s", i, w.title, w.handle, mark))
end

-- Find a specific window
local targetTitle = "Notepad"  -- Notepad
print("Looking for window: " .. targetTitle)

local result = wingman.window.find(targetTitle)

if result[2] then
    local hwnd = result[1]
    print("Window found!")

    -- Get the window title
    local title = wingman.window.getTitle(hwnd)
    print("Window title: " .. title)

    -- Get the window position and size
    local bounds = wingman.window.getBounds(hwnd)
    print(string.format("Window position: %d, %d", bounds.x, bounds.y))
    print(string.format("Window size: %d x %d", bounds.width, bounds.height))

    -- Activate the window
    print("Activating window...")
    wingman.window.activate(hwnd)
    wingman.util.sleep(500)

    -- Re-read the window bounds
    bounds = wingman.window.getBounds(hwnd)
    print(string.format("Window position after activation: %d, %d", bounds.x, bounds.y))

    -- Note: the current window module provides no move/resize interface
    -- (available capabilities: find/activate/getForeground/getTitle/getBounds/waitFor)
else
    print("Window not found: " .. targetTitle)
    print("Tip: open the Notepad window first")
end

print("Script finished!")