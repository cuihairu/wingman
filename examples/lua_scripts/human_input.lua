-- Humanized input example script
-- Demonstrates the wingman.human module (mouse_* / keyboard_* function families)

local wingman = require("wingman")

print("=== Humanized Input Example ===")

-- Configure humanization parameters (high-level fields: delay_min / delay_max / move_speed / typing_variance)
wingman.human.setConfig("delay_min", 50)
wingman.human.setConfig("delay_max", 150)
wingman.human.setConfig("move_speed", 1.0)
wingman.human.setConfig("typing_variance", 0.5)
print("Humanization parameters set\n")

-- Get the screen size
local screenWidth = wingman.screen.getScreenWidth()
local screenHeight = wingman.screen.getScreenHeight()
print(string.format("Screen size: %dx%d", screenWidth, screenHeight))

-- Demo 1: humanized mouse move
print("\n--- Demo 1: humanized mouse move ---")
print("The mouse will move along a Bezier curve to the screen center...")

local centerX = screenWidth / 2
local centerY = screenHeight / 2

wingman.human.mouse_move(centerX, centerY)
wingman.util.sleep(500)

-- Demo 2: click
print("\n--- Demo 2: click ---")
print("Clicking at the center position...")
wingman.human.mouse_click(centerX, centerY)
wingman.util.sleep(1000)

-- Demo 3: drag
print("\n--- Demo 3: drag ---")
print("Dragging from the center to the bottom-right corner...")
wingman.human.mouse_drag(centerX, centerY, centerX + 200, centerY + 200)
wingman.util.sleep(1000)

-- Demo 4: scroll
print("\n--- Demo 4: scroll ---")
print("Scrolling up...")
wingman.human.mouse_scroll(centerX, centerY, -120)
wingman.util.sleep(500)

print("Scrolling down...")
wingman.human.mouse_scroll(centerX, centerY, 120)
wingman.util.sleep(1000)

-- Demo 5: double click
print("\n--- Demo 5: double click ---")
print("Double-clicking at the center position...")
wingman.human.mouse_doubleClick(centerX, centerY)
wingman.util.sleep(1000)

-- Demo 6: right click
print("\n--- Demo 6: right click ---")
print("Right-clicking...")
wingman.human.mouse_rightClick(centerX, centerY)
wingman.util.sleep(1000)

-- Demo 7: keyboard input
print("\n--- Demo 7: keyboard input ---")
print("Pressing the F key...")
wingman.human.keyboard_press(0x46)  -- F key
wingman.util.sleep(1000)

-- Demo 8: text input (with random delays)
print("\n--- Demo 8: text input ---")
print("Typing the text 'Hello, World!'...")
wingman.human.keyboard_type("Hello, World!")
wingman.util.sleep(1000)

-- Demo 9: text input (with random casing)
print("\n--- Demo 9: text input (random casing) ---")
print("Typing the text 'random case'...")
wingman.human.keyboard_type("random case", true)
wingman.util.sleep(1000)

-- Practical example: automated click sequence
print("\n--- Practical example ---")
print("Running an automated click sequence...")

local positions = {
    {x = centerX - 100, y = centerY - 100},
    {x = centerX + 100, y = centerY - 100},
    {x = centerX + 100, y = centerY + 100},
    {x = centerX - 100, y = centerY + 100}
}

for i, pos in ipairs(positions) do
    print(string.format("Moving to position %d: (%d, %d)", i, pos.x, pos.y))
    wingman.human.mouse_click(pos.x, pos.y)
    wingman.util.sleep(500)
end

print("\n=== Example finished ===")
print("Tip: adjust the wingman.human.setConfig(key, value) parameters to change behavior")