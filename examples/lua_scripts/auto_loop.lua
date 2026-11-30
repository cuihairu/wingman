-- Wingman automation loop example
-- Demonstrates how to use triggers to implement an automation loop

local wingman = require("wingman")

print("=== Automation Loop Example ===")

-- Configure the trigger
local trigger = {
    name = "AutoPotionOnLowHP",
    condition = {
        type = "ColorFound",
        value = "0xFF0000",  -- red means low HP
        region = {x = 100, y = 100, width = 50, height = 50},
        tolerance = 10,
        interval = 100  -- check every 100ms
    },
    actions = {
        {type = "KeyPress", value = "49"},  -- press key 1
        {type = "Delay", value = 500}       -- delay 500ms
    },
    oneShot = false,   -- fire more than once
    cooldown = 2000    -- 2 second cooldown
}

-- Register the trigger with the server
local function registerTrigger(triggerConfig)
    local resp = wingman.http.post("http://localhost:8080/api/trigger/register",
                           wingman.json.encode(triggerConfig))
    if resp.success then
        local result = wingman.json.decode(resp.body)
        print(string.format("Trigger registered: ID=%s", result.triggerId))
        return result.triggerId
    else
        print("Failed to register trigger: " .. resp.body)
        return nil
    end
end

-- Main loop
local function mainLoop()
    print("Starting automation loop...")

    while true do
        -- Check the HP color (returns array: result[1]=point table or nil, result[2]=whether found)
        local result = wingman.screen.findColor(0xFF0000, {x = 100, y = 100, width = 50, height = 50}, 10)

        if result[2] then
            print("Low HP! Using potion...")
            wingman.input.key(49)  -- press key 1
            wingman.util.sleep(2000)  -- wait 2 seconds
        end

        wingman.util.sleep(100)  -- check every 100ms
    end
end

-- If run as a standalone script
if arg and arg[0] and arg[0]:match("auto_loop%.lua") then
    mainLoop()
end

print("=== Done ===")