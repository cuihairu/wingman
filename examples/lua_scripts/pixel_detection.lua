-- Pixel color detection example
-- Demonstrates how to find a specific color on screen

local wingman = require("wingman")

print("=== Pixel Color Detection Example ===")

-- Define the color to look for (red 0xFF0000)
local targetColor = 0xFF0000
local tolerance = 10  -- tolerance value

-- Get the screen size
local screenW = wingman.screen.getScreenWidth()
local screenH = wingman.screen.getScreenHeight()

-- Define the search region (full screen)
local region = {
    x = 0,
    y = 0,
    width = screenW,
    height = screenH
}

print("Looking for color: 0x" .. string.format("%X", targetColor))
print("Search region: " .. region.x .. "," .. region.y .. "," .. region.width .. "," .. region.height)

-- Find a single color point (returns array: result[1]=point table or nil, result[2]=whether found)
local result = wingman.screen.findColor(targetColor, region, tolerance)

if result[2] then
    local pt = result[1]
    print(string.format("Color found at position: (%d, %d)", pt.x, pt.y))

    -- Click at that position
    wingman.input.click(pt.x, pt.y)
    print("Clicked that position")
else
    print("Specified color not found")
end

wingman.util.sleep(500)
print("Script finished!")