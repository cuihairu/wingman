--[[
    UI Automation example script

    Demonstrates how to use UI Automation to operate Windows applications

    How to use:
    1. Open Notepad (notepad.exe)
    2. Run this script: wingman.exe script scripts/ui_automation_example.lua
]]

local wingman = require("wingman")

-- Wait for the Notepad window to appear (find returns array: result[1]=handle or nil, result[2]=whether found)
print("Waiting for the Notepad window...")
local result = wingman.window.find("Notepad")
if not result[2] then
    -- Try to launch a new Notepad
    print("Notepad not found, trying to start it...")
    wingman.process.start("notepad.exe")
    wingman.util.sleep(1000)
    result = wingman.window.find("Notepad")
end

if not result[2] then
    print("Error: unable to find the Notepad window")
    return
end

local hwnd = result[1]
print(string.format("Notepad window found (HWND: %d)", hwnd))

-- Get the UI Automation root element of the foreground window
local root = wingman.uia.from_foreground()
if not root then
    print("Error: unable to get the UI Automation element")
    return
end

print("UI Automation initialized")

-- Get all child elements (element methods use dot calls)
print("\n=== Notepad UI elements ===")
local children = root.get_children()
for i, child in ipairs(children) do
    local info = child.get_info()
    print(string.format("[%d] %s - %s (role: %d, visible: %s)",
        i, info.name, info.className, info.role,
        info.is_visible and "yes" or "no"))
end

-- Find the edit box
print("\n=== Finding the edit box ===")
local edit = wingman.uia.find_edit("")
if edit then
    print("Edit box found: " .. edit.get_info().name)

    -- Set the text
    edit.set_value("Hello from UI Automation!\nThis text was typed by a Lua script.\n")
    print("Text set")

    -- Wait a moment
    wingman.util.sleep(500)

    -- Get the text
    local value = edit.get_value()
    print("Current text length: " .. #value)
else
    print("Edit box not found")
end

-- Find the "File" menu in the menu bar
print("\n=== Finding a menu ===")
local fileMenu = wingman.uia.find_by_name("File")
if fileMenu then
    print("File menu found: " .. fileMenu.get_info().name)
    -- fileMenu.click()  -- uncomment to click the menu
end

-- Get an element from the screen center (the input module has no mouse position query; use the screen center for the demo)
print("\n=== Getting an element from the screen center ===")
local cx = math.floor(wingman.screen.getScreenWidth() / 2)
local cy = math.floor(wingman.screen.getScreenHeight() / 2)
print(string.format("Screen center: (%d, %d)", cx, cy))
local element = wingman.uia.from_point(cx, cy)
if element then
    local info = element.get_info()
    print(string.format("Element under the screen center: %s (role: %d)", info.name, info.role))
end

-- Find the close button in the Notepad title bar
print("\n=== Finding the close button ===")
local closeButton = wingman.uia.find_button("Close")
if closeButton then
    print("Close button found")
    -- closeButton.click()  -- uncomment to click the close button
else
    print("Close button not found")
end

-- Wait for a specific element to appear
print("\n=== Waiting-for-element test ===")
local testElement = wingman.uia.wait_for_name("nonexistent element", 2000)
if testElement then
    print("Element appeared")
else
    print("Element did not appear before timeout (expected behavior)")
end

print("\n=== UI Automation test finished ===")