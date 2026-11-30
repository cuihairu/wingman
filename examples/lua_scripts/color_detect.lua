-- Wingman color detection example
-- Demonstrates how to detect a specific color on screen

local wingman = require("wingman")

print("=== Color Detection Example ===")

-- Define the color to look for (red: 0xFF0000)
local targetColor = 0xFF0000

-- Detection region (full screen)
local region = {
    x = 0,
    y = 0,
    width = wingman.screen.getScreenWidth(),
    height = wingman.screen.getScreenHeight()
}

-- Tolerance value
local tolerance = 10

print("Searching for red...")

-- Find a single color point (returns array: result[1]=point table or nil, result[2]=whether found)
local result = wingman.screen.findColor(targetColor, region, tolerance)

if result[2] then
    print(string.format("Red found! Location: (%d, %d)", result[1].x, result[1].y))

    -- Click at that position
    wingman.input.click(result[1].x, result[1].y)
    print("Clicked")
else
    print("Red not found")
end

-- Find all red points
print("\nSearching for all red points...")
local points = wingman.screen.findColors(targetColor, region, tolerance, 10)

print(string.format("Found %d red points", #points))
for i, point in ipairs(points) do
    print(string.format("  [%d] (%d, %d)", i, point.x, point.y))
end

print("=== Done ===")