-- Wingman trigger configuration example (runnable script)
-- Build triggers programmatically with wingman.smarttrigger: create -> addCondition/addAction
-- -> setCheckInterval -> start.
--
-- Difference from a "config file" (in older versions this file was a global triggers
-- table with no runtime loader consuming it):
-- Triggers have no standalone config file format; conditions and actions must be
-- passed via addCondition/addAction;
-- There is no "cooldown" field (cooldown = WAIT action + setCheckInterval check interval);
-- There is no "enabled" field (disabled = created but not started).

local wingman = require("wingman")

-- 1. Skill cooldown detection: skill icon turns green (0x00FF00) -> press key 1, then wait 500ms for cooldown
if not wingman.smarttrigger.create("SkillCooldownCheck") then
    error("Failed to create trigger: SkillCooldownCheck")
end
wingman.smarttrigger.addCondition("SkillCooldownCheck", {
    type = "COLOR_FOUND",
    color = 0x00FF00,
    tolerance = 10,
    region = { x = 100, y = 100, width = 50, height = 50 }
})
wingman.smarttrigger.addAction("SkillCooldownCheck", { type = "KEY_PRESS", key = 49 })
wingman.smarttrigger.addAction("SkillCooldownCheck", { type = "WAIT", waitMs = 500 })
wingman.smarttrigger.setCheckInterval("SkillCooldownCheck", 500)

-- 2. Health monitoring: health bar region turns red (0xFF0000) -> press key 2 to drink a potion
wingman.smarttrigger.create("HealthMonitor")
wingman.smarttrigger.addCondition("HealthMonitor", {
    type = "COLOR_FOUND",
    color = 0xFF0000,
    tolerance = 15,
    region = { x = 50, y = 50, width = 20, height = 20 }
})
wingman.smarttrigger.addAction("HealthMonitor", { type = "KEY_PRESS", key = 50 })
wingman.smarttrigger.setCheckInterval("HealthMonitor", 2000)

-- 3. Mana monitoring: build only, do not start (equivalent to the old "disabled by default")
wingman.smarttrigger.create("ManaMonitor")
wingman.smarttrigger.addCondition("ManaMonitor", {
    type = "COLOR_FOUND",
    color = 0x0000FF,
    tolerance = 15,
    region = { x = 50, y = 80, width = 20, height = 20 }
})
wingman.smarttrigger.addAction("ManaMonitor", { type = "KEY_PRESS", key = 51 })
wingman.smarttrigger.setCheckInterval("ManaMonitor", 5000)

-- Start the configured triggers; start passes through the real result (returns false when there are no conditions/actions)
for _, name in ipairs({ "SkillCooldownCheck", "HealthMonitor" }) do
    print(("Starting %s: %s (running: %s)")
        :format(name, tostring(wingman.smarttrigger.start(name)),
                tostring(wingman.smarttrigger.isRunning(name))))
end
