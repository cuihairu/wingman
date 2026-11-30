-- Wingman game profile example
-- Demonstrates the multi-game profile management features

local wingman = require("wingman")

print("=== Wingman Game Profile Management Example ===\n")

-- 1. Set the profiles directory
print("1. Set the profiles directory")
wingman.gameprofile.setProfilesDirectory("./profiles")
print("Profiles directory: ./profiles\n")

-- 2. Scan the profiles directory
print("2. Scan the profiles directory")
wingman.gameprofile.scan()
print()

-- 3. Create a new game profile template
print("3. Create a game profile template")
local tpl = wingman.gameprofile.createTemplate("Example Game")  -- returns array: tpl[1]=id, tpl[2]=name
local profileId = tpl[1]
print(string.format("Profile ID: %s", profileId))
print(string.format("Profile name: %s\n", tpl[2]))

-- 4. List all profiles
print("4. List all profiles")
local profiles = wingman.gameprofile.list()
print("Available profiles:")
for i, id in ipairs(profiles) do
    print(string.format("  %d. %s", i, id))
end
print()

-- 5. Get profile details
print("5. Get profile details")
local prof = wingman.gameprofile.get(profileId)  -- returns array: prof[1]=name, prof[2]=window title; nil if not found
if prof then
    print(string.format("Profile: %s (%s)", prof[1], profileId))
end
print()

-- 6. Find a profile by window
print("6. Find a profile by window")
local found = wingman.gameprofile.findByWindow("Game")  -- returns array: found[1]=id, found[2]=name; nil if not found
if found then
    print(string.format("Profile found: %s (%s)", found[2], found[1]))
else
    print("No matching profile found")
end
print()

-- 7. Set the active profile
print("7. Set the active profile")
local success = wingman.gameprofile.setActive(profileId)
print(string.format("Active profile set: %s\n", tostring(success)))

-- 8. Get the active profile
print("8. Get the active profile")
local active = wingman.gameprofile.getActive()  -- returns array: active[1]=id, active[2]=name; nil if not found
if active then
    print(string.format("Current active: %s (%s)", active[2], active[1]))
else
    print("No active profile")
end
print()

-- 9. Profile file format example
print("9. Profile file format (INI)")
print([[
    [profile]
    id=my_game
    name=My Game
    version=1.0.0
    description=Game automation profile

    [window]
    title=Game Window Title
    process=game.exe
    exact_match=false

    [colors]
    hp_bar=255,0,0
    mp_bar=0,0,255
    enemy_target=255,255,0

    [images]
    btn_attack=images/attack.png
    btn_skill=images/skill.png
    icon_boss=images/boss_icon.png

    [triggers]
    low_hp=.pixel:100,100,255,0,0:onHpLow
    enemy_appeared=image:enemy.png:0.9:onEnemyFound
]])
print()

-- 10. Practical usage example
print("10. Practical usage - automatically select the game profile")
print([[
    -- Automatically select a profile based on the current window
    local hwnd = wingman.window.getForeground()
    local title = wingman.window.getTitle(hwnd)

    local found = wingman.gameprofile.findByWindow(title)
    if found then
        wingman.gameprofile.setActive(found[1])
        print("Profile loaded: " .. found[2])
    else
        print("No matching game profile found")
    end
]])
print()

print("=== Example finished ===")
print()
print("Usage notes:")
print("- Put game profiles under the profiles/ directory")
print("- One subdirectory per game, containing a profile.json file")
print("- Image files go in an images/ folder inside the same directory")