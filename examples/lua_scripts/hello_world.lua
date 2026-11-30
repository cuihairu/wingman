-- Wingman Hello World example
-- The most basic example script

local wingman = require("wingman")

print("=== Wingman Hello World ===")

-- Get screen size
local width = wingman.screen.getScreenWidth()
local height = wingman.screen.getScreenHeight()
print(string.format("Screen size: %d x %d", width, height))

-- Get mouse position
wingman.util.sleep(1000) -- wait 1 second
print("Script finished!")
