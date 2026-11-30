-- Wingman MMORPG game automation example
-- Demonstrates common automation scenarios in games

local wingman = require("wingman")

print("=== MMORPG Game Automation Example ===")
print("Warning: make sure you comply with the game's terms of service; automation may lead to a ban")
print()

-- ========== Configuration ==========

local Config = {
    -- HP/MP monitoring regions (adjust to the actual game)
    hpBar = {x = 100, y = 100, width = 200, height = 20},
    mpBar = {x = 100, y = 130, width = 200, height = 20},

    -- Color definitions (adjust to the actual game)
    colors = {
        hpLow = 0xFF0000,      -- red means low HP
        hpMedium = 0xFFFF00,   -- yellow means medium HP
        hpHigh = 0x00FF00,     -- green means high HP
        mpLow = 0x0000FF,      -- blue means low MP
        enemy = 0xFF0000,      -- enemy marker color
        item = 0xFFFF00,       -- item pickup color
        skillReady = 0x00FF00  -- skill ready color
    },

    -- Key configuration (Windows virtual key codes)
    keys = {
        hpPotion = 0x31,     -- key 1
        mpPotion = 0x32,     -- key 2
        skill1 = 0x33,       -- key 3
        skill2 = 0x34,       -- key 4
        skill3 = 0x35,       -- key 5
        autoAttack = 0x30    -- key 0
    },

    -- Delay configuration (milliseconds)
    delays = {
        check = 100,        -- check interval
        potion = 2000,      -- potion cooldown
        skill = 500,        -- skill cast interval
        pickup = 300,       -- item pickup interval
        human = 50          -- humanized random delay range
    }
}

-- ========== Utility functions ==========

-- Humanized random delay
local function humanDelay(baseMs)
    local variation = Config.delays.human
    local delay = baseMs + math.random(-variation, variation)
    wingman.util.sleep(delay)
end

-- Send a key press
local function pressKey(key)
    wingman.input.keyDown(key)
    wingman.util.sleep(50)
    wingman.input.keyUp(key)
end

-- Detect the HP percentage
local function detectHP()
    -- Detect the color in the health bar region
    local x = Config.hpBar.x + Config.hpBar.width / 2
    local y = Config.hpBar.y + Config.hpBar.height / 2
    local color = wingman.screen.getPixel(x, y)

    -- Determine the HP level from the color
    if color.r == 255 and color.g == 0 and color.b == 0 then
        return "low"  -- red, low HP
    elseif color.r == 255 and color.g == 255 and color.b == 0 then
        return "medium"  -- yellow, medium HP
    else
        return "high"  -- green or other, high HP
    end
end

-- ========== Auto potion ==========

local AutoPotion = {
    lastHPTime = 0,
    lastMPTime = 0,
    enabled = true
}

function AutoPotion.check()
    if not AutoPotion.enabled then
        return
    end

    local now = wingman.util.getTime()
    local hpStatus = detectHP()

    -- HP low and cooldown finished
    if hpStatus == "low" and (now - AutoPotion.lastHPTime) > Config.delays.potion then
        print(string.format("[%d] Low HP! Using health potion", wingman.util.getTime()))
        pressKey(Config.keys.hpPotion)
        AutoPotion.lastHPTime = now
        humanDelay(200)
    end

    -- MP detection (simplified)
    local x = Config.mpBar.x + 10
    local y = Config.mpBar.y + Config.mpBar.height / 2
    local mpColor = wingman.screen.getPixel(x, y)

    if mpColor.b > 200 and (now - AutoPotion.lastMPTime) > Config.delays.potion then
        print(string.format("[%d] Low MP! Using mana potion", wingman.util.getTime()))
        pressKey(Config.keys.mpPotion)
        AutoPotion.lastMPTime = now
        humanDelay(200)
    end
end

-- ========== Auto combat ==========

local AutoCombat = {
    enabled = false,
    lastSkillTime = {},
    currentTarget = false
}

function AutoCombat.findTarget()
    -- Look for the enemy color in the screen center region
    local centerX = wingman.screen.getScreenWidth() / 2
    local centerY = wingman.screen.getScreenHeight() / 2
    local searchRadius = 200

    -- Find the enemy color (returns array: result[1]=point table or nil, result[2]=whether found)
    local result = wingman.screen.findColor(
        Config.colors.enemy,
        {
            x = centerX - searchRadius,
            y = centerY - searchRadius,
            width = searchRadius * 2,
            height = searchRadius * 2
        },
        10
    )

    if result[2] then
        local pt = result[1]
        -- Use humanized move and click on the enemy
        wingman.input.move(pt.x, pt.y, 200)
        humanDelay(100)
        wingman.input.click(pt.x, pt.y)
        AutoCombat.currentTarget = true
        print(string.format("[%d] Target selected", wingman.util.getTime()))
    end

    return result[2]
end

function AutoCombat.castSkills()
    local now = wingman.util.getTime()

    -- Skill 1
    if (now - (AutoCombat.lastSkillTime[1] or 0)) > Config.delays.skill then
        pressKey(Config.keys.skill1)
        AutoCombat.lastSkillTime[1] = now
        humanDelay(100)
    end

    -- Skill 2
    if (now - (AutoCombat.lastSkillTime[2] or 0)) > Config.delays.skill * 2 then
        pressKey(Config.keys.skill2)
        AutoCombat.lastSkillTime[2] = now
        humanDelay(100)
    end

    -- Skill 3
    if (now - (AutoCombat.lastSkillTime[3] or 0)) > Config.delays.skill * 3 then
        pressKey(Config.keys.skill3)
        AutoCombat.lastSkillTime[3] = now
        humanDelay(100)
    end
end

function AutoCombat.check()
    if not AutoCombat.enabled then
        return
    end

    -- If there is no target, find one
    if not AutoCombat.currentTarget then
        AutoCombat.findTarget()
    else
        -- Has a target, cast skills
        AutoCombat.castSkills()
    end
end

function AutoCombat.clearTarget()
    AutoCombat.currentTarget = false
end

-- ========== Auto loot ==========

local AutoLoot = {
    enabled = true,
    lastLootTime = 0
}

function AutoLoot.check()
    if not AutoLoot.enabled then
        return
    end

    local now = wingman.util.getTime()
    if (now - AutoLoot.lastLootTime) < Config.delays.pickup then
        return
    end

    -- Look for ground items
    local screenWidth = wingman.screen.getScreenWidth()
    local screenHeight = wingman.screen.getScreenHeight()

    -- Scan from the bottom upward
    for y = screenHeight - 100, screenHeight - 300, -30 do
        for x = 100, screenWidth - 100, 50 do
            local color = wingman.screen.getPixel(x, y)

            -- Detect the item color (yellow)
            if color.r == 255 and color.g == 255 and color.b == 0 then
                print(string.format("[%d] Item found at (%d, %d)", wingman.util.getTime(), x, y))

                -- Humanized move and click
                wingman.input.move(x, y, 150)
                humanDelay(50)
                wingman.input.click(x, y)

                AutoLoot.lastLootTime = now
                return
            end
        end
    end
end

-- ========== Main loop ==========

local Automation = {
    running = true
}

function Automation.start()
    print("Starting automation loop...")

    -- The current input module has no key-state query API (no isKeyDown);
    -- here we demo with a fixed number of rounds; stopping a long-running loop can be left to the host stop or smarttrigger
    local maxLoops = 600  -- check interval 100ms, about 60s
    local loops = 0

    while Automation.running and loops < maxLoops do
        loops = loops + 1

        -- Run each module
        AutoPotion.check()
        AutoCombat.check()
        AutoLoot.check()

        -- Check interval
        wingman.util.sleep(Config.delays.check)
    end

    print("Automation stopped")
end

-- ========== Status display ==========

function Automation.showStatus()
    print("\n=== Current Status ===")
    print(string.format("Auto potion: %s", AutoPotion.enabled and "enabled" or "disabled"))
    print(string.format("Auto combat: %s", AutoCombat.enabled and "enabled" or "disabled"))
    print(string.format("Auto loot: %s", AutoLoot.enabled and "enabled" or "disabled"))
    print(string.format("Detected HP status: %s", detectHP()))
    print("==================\n")
end

-- ========== Hotkey toggle ==========

function Automation.toggleModule(moduleName)
    if moduleName == "potion" then
        AutoPotion.enabled = not AutoPotion.enabled
        print(string.format("Auto potion: %s", AutoPotion.enabled and "enabled" or "disabled"))
    elseif moduleName == "combat" then
        AutoCombat.enabled = not AutoCombat.enabled
        print(string.format("Auto combat: %s", AutoCombat.enabled and "enabled" or "disabled"))
    elseif moduleName == "loot" then
        AutoLoot.enabled = not AutoLoot.enabled
        print(string.format("Auto loot: %s", AutoLoot.enabled and "enabled" or "disabled"))
    end
end

-- ========== Test mode ==========

function Automation.test()
    print("\n=== Test Mode ===")

    print("Testing HP detection...")
    local hp = detectHP()
    print(string.format("HP status: %s", hp))

    print("\nTesting key press...")
    pressKey(Config.keys.hpPotion)
    print("Key pressed: " .. Config.keys.hpPotion)

    print("\n=== Test complete ===")
    Automation.showStatus()
end

-- ========== Command-line interface ==========

local commands = {
    ["start"] = function()
        Automation.start()
    end,
    ["stop"] = function()
        Automation.running = false
    end,
    ["status"] = function()
        Automation.showStatus()
    end,
    ["test"] = function()
        Automation.test()
    end,
    ["potion"] = function()
        Automation.toggleModule("potion")
    end,
    ["combat"] = function()
        Automation.toggleModule("combat")
    end,
    ["loot"] = function()
        Automation.toggleModule("loot")
    end,
    ["help"] = function()
        print("\n=== Command List ===")
        print("start   - start automation")
        print("stop    - stop automation")
        print("status  - show status")
        print("test    - test mode")
        print("potion  - toggle auto potion")
        print("combat  - toggle auto combat")
        print("loot    - toggle auto loot")
        print("help    - show help")
        print("Press F10 to stop automation at any time")
        print("==================\n")
    end
}

-- ========== Main entry ==========

if arg and arg[1] then
    local cmd = arg[1]
    if commands[cmd] then
        commands[cmd]()
    else
        print("Unknown command: " .. cmd)
        commands["help"]()
    end
else
    -- Run the test by default
    commands["test"]()
end

print("\nTip: run 'wingman scripts/examples/mmorpg_automation.lua start' to start automation")
print("=== Done ===")