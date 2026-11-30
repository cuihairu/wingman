-- Wingman MVP example script
-- Demonstrates the basic screen capture and input simulation features

local wingman = require("wingman")

print("=== Wingman MVP Example ===")
print()

-- 1. Get screen information
print("1. Screen info:")
local screenWidth = wingman.screen.getScreenWidth()
local screenHeight = wingman.screen.getScreenHeight()
print("   Screen size: " .. screenWidth .. "x" .. screenHeight)
print()

-- 2. Capture the screen
print("2. Capturing the screen...")
local captured = wingman.screen.captureRegion({ x = 0, y = 0, width = 800, height = 600 })
if captured then
    print("   Screenshot succeeded: 800x600")
else
    print("   Screenshot failed")
end
print()

-- 3. Get a pixel color
print("3. Get pixel color:")
local x = math.floor(screenWidth / 2)
local y = math.floor(screenHeight / 2)
local pixel = wingman.screen.getPixel(x, y)
if pixel then
    print("   Screen center (" .. x .. "," .. y .. ") color: RGB(" .. pixel.r .. "," .. pixel.g .. "," .. pixel.b .. ")")
end
print()

-- 4. Find a color
print("4. Find white pixels:")
local white = { r = 255, g = 255, b = 255 }
local result = wingman.screen.findColor(white, { x = 0, y = 0, width = 400, height = 300 }, 10)
if result[2] then
    print("   White pixel found: (" .. result[1].x .. "," .. result[1].y .. ")")
else
    print("   White pixel not found")
end
print()

-- 5. Foreground window
print("5. Foreground window:")
local hwnd = wingman.window.getForeground()
if hwnd and hwnd ~= 0 then
    print("   Foreground window title: " .. wingman.window.getTitle(hwnd))
else
    print("   Unable to get the foreground window")
end
print()

-- 6. Mouse move (with animation)
print("6. Mouse move demo:")
local targetX = 500
local targetY = 300
print("   Moving the mouse to (" .. targetX .. "," .. targetY .. ")")
wingman.input.move(targetX, targetY, 500)  -- 500ms animation
wingman.input.delay(200)
print()

-- 7. Click demo
print("7. Click demo:")
print("   Performing a left click...")
wingman.input.click(targetX, targetY, 0)  -- 0=left button (default)
wingman.input.delay(500)
print()

-- 8. Keyboard demo
print("8. Keyboard demo:")
print("   Sending the 'Hello' text...")
wingman.input.type("Hello")
wingman.input.delay(200)
print()

-- 9. Combined operations
print("9. Combined operations:")
print("   Moving the mouse and clicking...")
wingman.input.move(600, 350, 300)
wingman.input.delay(100)
wingman.input.click(600, 350)
wingman.input.delay(300)
wingman.input.key(0x1B)  -- ESC key
print()

print("=== Example finished ===")
print("Tip: press Ctrl+C to exit the script")