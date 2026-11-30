-- Wingman image matching example
-- Demonstrates how to do image matching with OpenCV

local wingman = require("wingman")

print("=== Image Matching Example ===")

-- Image file path (must be prepared in advance)
local imagePath = "scripts/images/button.png"

-- Detection region
local region = {
    x = 0,
    y = 0,
    width = wingman.screen.getScreenWidth(),
    height = wingman.screen.getScreenHeight()
}

-- Match threshold (0.0 - 1.0)
local threshold = 0.9

print(string.format("Searching for image: %s", imagePath))

-- Find the image (returns array: result[1]=point table or nil, result[2]=whether found)
local result = wingman.screen.findImage(imagePath, region, threshold)

if result[2] then
    local pt = result[1]
    print(string.format("Image found! Location: (%d, %d)", pt.x, pt.y))

    -- Click the image center
    wingman.input.click(pt.x, pt.y)
    print("Clicked")

    -- Random delay to simulate human operation
    wingman.input.randomDelay(100, 300)
else
    print("Image not found")
end

print("=== Done ===")