-- Wingman window operations example
-- Demonstrates window lookup, activation, moving, and other operations.

local wingman = require("wingman")

print("=== Window Operations Example ===")

-- Get the foreground window
local function getForegroundWindow()
    local hwnd = wingman.window.getForeground()
    if hwnd and hwnd ~= 0 then
        local title = wingman.window.getTitle(hwnd)
        local bounds = wingman.window.getBounds(hwnd)
        print(string.format("Foreground window: %s", title))
        print(string.format("  Position: (%d, %d)", bounds.x, bounds.y))
        print(string.format("  Size: %dx%d", bounds.width, bounds.height))
        return hwnd, title
    end
    return nil, nil
end

-- Look up a window (find returns an array: result[1]=handle or nil, result[2]=whether found)
local function findWindow(titlePattern)
    print(string.format("Looking for window: %s", titlePattern))
    local result = wingman.window.find(titlePattern)
    if result[2] then
        local hwnd = result[1]
        print(string.format("Window found! HWND: %d", hwnd))
        return hwnd
    else
        print("Window not found")
        return 0
    end
end

-- Wait for a window to appear (waitFor returns whether it appeared before the timeout; find again for the handle)
local function waitForWindow(titlePattern, timeout)
    timeout = timeout or 10000  -- default 10 seconds
    print(string.format("Waiting for window: %s (timeout: %dms)", titlePattern, timeout))

    if wingman.window.waitFor(titlePattern, timeout) then
        local result = wingman.window.find(titlePattern)
        local hwnd = result[2] and result[1] or 0
        print(string.format("Window appeared! HWND: %d", hwnd))
        return hwnd
    else
        print("Timed out waiting for window")
        return 0
    end
end

-- Activate a window
local function activateWindow(hwnd)
    if wingman.window.activate(hwnd) then
        print("Window activated")
        return true
    else
        print("Failed to activate window")
        return false
    end
end

-- Example: Notepad operations
local function notepadExample()
    print("\n--- Notepad Example ---")

    -- Look for Notepad
    local hwnd = findWindow("Notepad")
    if hwnd == 0 then
        print("Notepad is not running, trying to start it...")
        wingman.process.start("notepad.exe")
        wingman.util.sleep(1000)
        hwnd = waitForWindow("Notepad", 5000)
    end

    if hwnd ~= 0 then
        -- Activate Notepad
        activateWindow(hwnd)

        -- Read current position and size
        local bounds = wingman.window.getBounds(hwnd)
        print(string.format("Notepad current position: (%d, %d)", bounds.x, bounds.y))
        print(string.format("Notepad current size: %dx%d", bounds.width, bounds.height))

        -- Note: the current window module has no setBounds/move/resize API; this example only reads and displays
        wingman.util.sleep(2000)
    end
end

-- Example: list all top-level windows
local function listAllWindows()
    print("\n--- List All Windows ---")

    local windows = wingman.node.getWindows()
    for i, w in ipairs(windows) do
        local mark = w.isForeground and " [foreground]" or ""
        print(string.format("  [%d] %s (HWND: %d)%s", i, w.title, w.handle, mark))
    end
end

-- Run the examples
getForegroundWindow()
notepadExample()
listAllWindows()

print("=== Done ===")
