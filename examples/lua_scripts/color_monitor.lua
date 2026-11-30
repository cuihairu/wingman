-- Color monitor
-- Monitors a specified screen region for color changes and acts when the target color is detected

local wingman = require("wingman")

-- ==================== Configuration ====================

-- Monitored region (screen coordinates)
local MONITOR_REGION = {
    x = 100,
    y = 100,
    width = 50,
    height = 50
}

-- Target color (green means the skill cooldown has finished)
local TARGET_COLOR = {
    r = 0,
    g = 255,
    b = 0
}

-- Color tolerance (0-255)
local COLOR_TOLERANCE = 30

-- Action to perform once the color is detected
local ACTION = {
    type = "key",      -- key, click, wait
    key = 0x31,        -- key 1 (virtual key code)
    description = "Press key 1 to cast the skill"
}

-- Check interval (milliseconds)
local CHECK_INTERVAL = 100

-- Cooldown (milliseconds) - prevents duplicate triggering
local COOLDOWN = 2000

-- ==================== Main program ====================

print("=== Color Monitor ===")
print(string.format("Monitored region: (%d,%d) %dx%d", MONITOR_REGION.x, MONITOR_REGION.y, MONITOR_REGION.width, MONITOR_REGION.height))
print(string.format("Target color: RGB(%d,%d,%d)", TARGET_COLOR.r, TARGET_COLOR.g, TARGET_COLOR.b))
print(string.format("Color tolerance: %d", COLOR_TOLERANCE))
print(string.format("Action: %s", ACTION.description))
print("Press Ctrl+C to stop monitoring")
print()

local lastTriggerTime = 0
local triggerCount = 0

-- Virtual key code constants
local VK = {
    ["1"] = 0x31,
    ["2"] = 0x32,
    ["3"] = 0x33,
    ["4"] = 0x34,
    ["5"] = 0x35,
    F1 = 0x70,
    F2 = 0x71,
    F3 = 0x72,
    F4 = 0x73,
    F5 = 0x74,
    SPACE = 0x20,
    ENTER = 0x0D,
    ESC = 0x1B
}

-- Get the current time (milliseconds): os is disabled in the sandbox, use util.getTime (epoch milliseconds)
function getTime()
    return wingman.util.getTime()
end

-- Check whether we are in cooldown
function isInCooldown()
    return (getTime() - lastTriggerTime) < COOLDOWN
end

-- Execute the action
function executeAction()
    if isInCooldown() then
        return
    end

    triggerCount = triggerCount + 1
    lastTriggerTime = getTime()
    local timestamp = wingman.util.getTime()  -- os disabled in sandbox: epoch milliseconds

    if ACTION.type == "key" then
        print(string.format("[%s] Triggered! #%d - key press", timestamp, triggerCount))
        wingman.input.key(ACTION.key)
    elseif ACTION.type == "click" then
        print(string.format("[%s] Triggered! #%d - click", timestamp, triggerCount))
        local centerX = MONITOR_REGION.x + MONITOR_REGION.width / 2
        local centerY = MONITOR_REGION.y + MONITOR_REGION.height / 2
        wingman.input.click(centerX, centerY)
    end
end

-- Main monitoring loop
while true do
    -- Check the target color (returns array: result[1]=point table or nil, result[2]=whether found)
    local result = wingman.screen.findColor(TARGET_COLOR, MONITOR_REGION, COLOR_TOLERANCE)

    if result[2] then
        executeAction()
    end

    -- Wait until the next check
    wingman.input.delay(CHECK_INTERVAL)
end