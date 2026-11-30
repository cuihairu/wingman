-- Wingman batch template management example
-- Demonstrates named template registration (templateAdd/templateRemove/templateHas/templateList)
-- and batch recognition (templateFindAll). For a single image search, see image_matching.lua.

local wingman = require("wingman")

print("=== Batch Template Management Example ===")

-- ========== Register templates ==========

-- Registration checks: the path must exist and duplicate names are rejected (call templateRemove first to re-register).
-- Template files are best placed alongside the script in the same resource directory; relative or absolute paths both work.
local TEMPLATES = {
    { name = "start_button", path = "templates/start_button.png" },
    { name = "shop_icon",    path = "templates/shop_icon.png" },
    { name = "close_x",      path = "templates/close_x.png" },
}

local function registerAll()
    for _, tpl in ipairs(TEMPLATES) do
        if wingman.vision.templateAdd(tpl.name, tpl.path) then
            print(string.format("Registered: %s -> %s", tpl.name, tpl.path))
        else
            print(string.format("Registration failed (path missing or duplicate name): %s", tpl.name))
        end
    end
end

registerAll()

-- ========== Query registration state ==========

print("\n--- Registered templates ---")
for _, item in ipairs(wingman.vision.templateList()) do
    print(string.format("  %s => %s", item.name, item.path))
end
print("templateHas('shop_icon'): " .. tostring(wingman.vision.templateHas("shop_icon")))

-- ========== Batch recognition ==========

-- One call finds all registered templates on screen; each returned item has the form
-- { name, found, position?, confidence?, region? }, with found=false for misses.
-- The names filter limits the search to specific templates (unknown names are skipped); threshold/region have the same meaning as in findImage.
print("\n--- Full batch recognition ---")
for _, hit in ipairs(wingman.vision.templateFindAll()) do
    if hit.found then
        print(string.format("Hit %s @ (%d, %d) conf=%.2f",
            hit.name, hit.position.x, hit.position.y, hit.confidence))
    else
        print(string.format("Miss %s", hit.name))
    end
end

print("\n--- Filtered batch recognition (only start_button / close_x, threshold 0.85) ---")
local hits = wingman.vision.templateFindAll({ "start_button", "close_x" }, 0.85)
for _, hit in ipairs(hits) do
    print(string.format("  %s: %s", hit.name, hit.found and "hit" or "miss"))
end

-- Typical usage: click on a hit
for _, hit in ipairs(wingman.vision.templateFindAll()) do
    if hit.found and hit.name == "close_x" then
        wingman.input.click(hit.position.x, hit.position.y)
        print("Clicked close_x")
        break
    end
end

-- ========== Unregister templates ==========

print("\n--- Unregister ---")
for _, tpl in ipairs(TEMPLATES) do
    wingman.vision.templateRemove(tpl.name)
end
print("templateHas('shop_icon'): " .. tostring(wingman.vision.templateHas("shop_icon")))

print("\n=== Done ===")