-- Image matching example
-- Demonstrates how to do image recognition with OpenCV

local wingman = require("wingman")

print("=== Image Matching Example ===")

-- Template image path (prepare a small PNG image)
local templatePath = "template.png"

-- Get the screen size
local screenW = wingman.screen.getScreenWidth()
local screenH = wingman.screen.getScreenHeight()

-- Define the search region
local region = {
    x = 0,
    y = 0,
    width = screenW,
    height = screenH
}

-- Match threshold (0.0 - 1.0, higher is stricter)
local threshold = 0.85

print("Looking for image: " .. templatePath)
print("Match threshold: " .. threshold)

-- Find the image (returns array: result[1]=point table or nil, result[2]=whether found)
local result = wingman.screen.findImage(templatePath, region, threshold)

if result[2] then
    local pt = result[1]
    print(string.format("Image found at position: (%d, %d)", pt.x, pt.y))

    -- Move the mouse to that position
    wingman.input.move(pt.x, pt.y, 500) -- 500ms smooth move
    wingman.util.sleep(100)

    -- Click
    wingman.input.click(pt.x, pt.y)
    print("Clicked that position")
else
    print("No matching image found")
    print("Tip: make sure the template.png file exists")
end

print("Script finished!")