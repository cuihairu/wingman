# Wingman template batch management example
# Register named templates + match them all in one call (counterpart of
# lua_scripts/template_batch.lua).
# For single-template matching see image_matching.

import wingman

print("=== Template Batch Management Example ===")

# ========== Registering templates ==========

# Registration-time validation: the path must exist and duplicate names are
# rejected (template_remove first before re-registering).
TEMPLATES = [
    ("start_button", "templates/start_button.png"),
    ("shop_icon", "templates/shop_icon.png"),
    ("close_x", "templates/close_x.png"),
]

for name, path in TEMPLATES:
    if wingman.vision.template_add(name, path):
        print(f"registered: {name} -> {path}")
    else:
        print(f"registration failed (path missing or duplicate name): {name}")

# ========== Querying registration state ==========

print("--- Registry ---")
for item in wingman.vision.template_list():
    print(f"  {item['name']} => {item['path']}")
print("template_has('shop_icon') =", wingman.vision.template_has("shop_icon"))

# ========== Batch matching ==========

# One call finds every registered template on screen; each item of the
# returned list looks like {"name", "found", "position"?, "confidence"?,
# "region"?}, with found=False for misses.
print("--- Full batch match ---")
for hit in wingman.vision.template_find_all():
    if hit["found"]:
        pos = hit["position"]
        print(f"hit {hit['name']} @ ({pos['x']}, {pos['y']}) conf={hit['confidence']:.2f}")
    else:
        print(f"miss {hit['name']}")

# The names filter matches only the listed templates (unknown names are
# skipped); threshold/region semantics are the same as find_image.
print("--- Filtered batch match (only start_button / close_x, threshold 0.85) ---")
for hit in wingman.vision.template_find_all(["start_button", "close_x"], 0.85):
    print(f"  {hit['name']}: {'hit' if hit['found'] else 'miss'}")

# Typical usage: click when hit
for hit in wingman.vision.template_find_all():
    if hit["found"] and hit["name"] == "close_x":
        wingman.input.click(hit["position"]["x"], hit["position"]["y"])
        print("clicked close_x")
        break

# ========== Unregistering templates ==========

print("--- Unregister ---")
for name, _ in TEMPLATES:
    wingman.vision.template_remove(name)
print("template_has('shop_icon') =", wingman.vision.template_has("shop_icon"))

print("=== Done ===")
