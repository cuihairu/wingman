-- Wingman trigger example
-- Demonstrates wingman.smarttrigger creation, condition/action configuration, start/stop, and state queries

local wingman = require("wingman")

print("=== Trigger Example ===")

-- 1. Create triggers
local names = { "AutoPotionOnLowHP", "DetectEnemyAndAttack", "ConfirmOnPromptText" }
for _, name in ipairs(names) do
    if wingman.smarttrigger.create(name) then
        print("Trigger created: " .. name)
    end
end

-- 2. Configure conditions and actions

-- AutoPotionOnLowHP: red appears in the health bar region -> press key 1 + wait 2 seconds (skill CD)
wingman.smarttrigger.addCondition("AutoPotionOnLowHP", {
    type = "COLOR_FOUND",
    color = 0xFF0000,        -- red
    tolerance = 10,
    region = { x = 100, y = 100, width = 50, height = 50 }  -- health bar region
})
wingman.smarttrigger.addAction("AutoPotionOnLowHP", { type = "KEY_PRESS", key = 49 })  -- press key 1
wingman.smarttrigger.addAction("AutoPotionOnLowHP", { type = "WAIT", waitMs = 2000 })
wingman.smarttrigger.setCheckInterval("AutoPotionOnLowHP", 500)

-- DetectEnemyAndAttack: enemy icon appears anywhere on screen -> click + press skill keys in sequence
wingman.smarttrigger.addCondition("DetectEnemyAndAttack", {
    type = "IMAGE_FOUND",
    template = "enemy.png",  -- enemy icon
    threshold = 0.85,        -- 85% similarity
    region = { x = 0, y = 0, width = 1920, height = 1080 }
})
wingman.smarttrigger.addAction("DetectEnemyAndAttack", { type = "CLICK", x = 0, y = 0 })
wingman.smarttrigger.addAction("DetectEnemyAndAttack", { type = "WAIT", waitMs = 500 })
wingman.smarttrigger.addAction("DetectEnemyAndAttack", { type = "KEY_PRESS", key = 49 })  -- skill 1
wingman.smarttrigger.addAction("DetectEnemyAndAttack", { type = "KEY_PRESS", key = 50 })  -- skill 2
wingman.smarttrigger.addAction("DetectEnemyAndAttack", { type = "KEY_PRESS", key = 51 })  -- skill 3
wingman.smarttrigger.setCheckInterval("DetectEnemyAndAttack", 1000)

-- ConfirmOnPromptText: OCR matches "Confirm" -> log a message
wingman.smarttrigger.addCondition("ConfirmOnPromptText", {
    type = "OCR_CONTAINS",
    text = "Confirm",
    region = { x = 0, y = 0, width = 800, height = 200 }
})
wingman.smarttrigger.addAction("ConfirmOnPromptText", { type = "LOG", message = "Confirmation prompt detected!" })
wingman.smarttrigger.setCheckInterval("ConfirmOnPromptText", 1000)

print("\nConfigured " .. #names .. " triggers:")
for i, name in ipairs(names) do
    print(string.format("  %d. %s", i, name))
end

-- 3. Start the triggers
print("\nStarting triggers...")
for _, name in ipairs(names) do
    if wingman.smarttrigger.start(name) then
        print("Started: " .. name)
    else
        print("Failed to start: " .. name)
    end
end

-- 4. Query running state
print("\nRunning state:")
for _, name in ipairs(names) do
    print(string.format("  %s running: %s, condition count: %d",
        name,
        tostring(wingman.smarttrigger.isRunning(name)),
        wingman.smarttrigger.getTriggerCount(name)))
end

-- 5. Demo window (the trigger polls conditions in the background at the check interval)
print("\nTriggers running (5 second demo window)...")
wingman.util.sleep(5000)

-- 6. Stop and remove the triggers
for _, name in ipairs(names) do
    wingman.smarttrigger.stop(name)
    wingman.smarttrigger.remove(name)
end

print("\n=== Trigger Example Finished ===")