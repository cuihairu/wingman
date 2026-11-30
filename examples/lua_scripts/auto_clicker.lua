-- Auto clicker example
-- Detect a specified color and click automatically

local wingman = require("wingman")

-- Configuration
local CONFIG = {
    -- Target color (red)
    targetColor = { r = 255, g = 0, b = 0 },
    -- Search region
    searchRegion = { x = 0, y = 0, width = 800, height = 600 },
    -- Color tolerance
    tolerance = 20,
    -- Maximum number of clicks (0 means unlimited)
    maxClicks = 5,
    -- Click interval (milliseconds)
    clickInterval = 1000,
    -- Mouse move animation duration
    moveDuration = 200
}

print("=== Auto Clicker ===")
print("Target color: RGB(" .. CONFIG.targetColor.r .. "," .. CONFIG.targetColor.g .. "," .. CONFIG.targetColor.b .. ")")
print("Search region: " .. CONFIG.searchRegion.width .. "x" .. CONFIG.searchRegion.height)
print("Color tolerance: " .. CONFIG.tolerance)
print("Max clicks: " .. (CONFIG.maxClicks > 0 and CONFIG.maxClicks or "unlimited"))
print("Press Ctrl+C to stop the script")
print()

local clickCount = 0
local running = true

-- Ctrl+C handler
function onExit()
    print()
    print("=== Script stopped ===")
    print("Total clicks: " .. clickCount)
    return
end

-- Main loop
while running do
    -- Check whether the maximum number of clicks has been reached
    if CONFIG.maxClicks > 0 and clickCount >= CONFIG.maxClicks then
        print("Reached max clicks, script ending")
        break
    end

    -- Find the target color (returns array: result[1]=point table or nil, result[2]=whether found)
    local result = wingman.screen.findColor(CONFIG.targetColor, CONFIG.searchRegion, CONFIG.tolerance)

    if result[2] then
        -- Target found, perform click
        clickCount = clickCount + 1
        local timestamp = wingman.util.getTime()  -- os disabled in sandbox: epoch milliseconds
        local pt = result[1]
        print("[" .. timestamp .. "] Target found! Click #" .. clickCount .. " at (" .. pt.x .. "," .. pt.y .. ")")

        -- Move the mouse and click
        wingman.input.move(pt.x, pt.y, CONFIG.moveDuration)
        wingman.input.delay(50)
        wingman.input.click(pt.x, pt.y)  -- left button is the default

        -- Wait the specified time
        wingman.input.delay(CONFIG.clickInterval)
    else
        -- Target not found
        print("Target not found, waiting...")
        wingman.input.delay(500)
    end
end

print("Script ended")