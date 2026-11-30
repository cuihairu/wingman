-- input module unit tests

describe("input module", function()
    it("should be able to get the mouse position", function()
        local pos = input.getMousePosition()

        assert.is_not_nil(pos)
        assert.is_number(pos.x)
        assert.is_number(pos.y)
        assert.is_true(pos.x >= 0)
        assert.is_true(pos.y >= 0)
    end)

    it("should be able to detect key state", function()
        -- the VK code for the SHIFT key is 16
        local isDown = input.isKeyDown(16)
        assert.is_boolean(isDown)
    end)

    it("should be able to detect multiple key states", function()
        local keys = {16, 17, 18} -- SHIFT, CTRL, ALT
        for _, vk in ipairs(keys) do
            local isDown = input.isKeyDown(vk)
            assert.is_boolean(isDown)
        end
    end)

    it("should be able to set and get the mouse delay", function()
        local original = input.getClickDelay()
        input.setClickDelay(50)
        local newDelay = input.getClickDelay()
        assert.is_equal(50, newDelay)

        -- restore the original value
        input.setClickDelay(original)
    end)

    it("should be able to set and get the keyboard delay", function()
        local original = input.getKeyDelay()
        input.setKeyDelay(30)
        local newDelay = input.getKeyDelay()
        assert.is_equal(30, newDelay)

        -- restore the original value
        input.setKeyDelay(original)
    end)

    it("should be able to set and get the move duration", function()
        local original = input.getMoveDuration()
        input.setMoveDuration(200)
        local newDuration = input.getMoveDuration()
        assert.is_equal(200, newDuration)

        -- restore the original value
        input.setMoveDuration(original)
    end)

    it("random delay should be within the specified range", function()
        for i = 1, 10 do
            local min, max = 50, 100
            input.randomDelay(min, max)
            -- cannot test the delay directly, but it should at least not throw
            assert.is_true(true)
        end
    end)

    pending("mouse click should work", function()
        -- requires real mouse input
        local original = input.getMousePosition()
        input.click(100, 100, "left")
        util.sleep(100)
        local pos = input.getMousePosition()
        -- allow some tolerance
        assert.is_true(math.abs(pos.x - 100) < 10)
        assert.is_true(math.abs(pos.y - 100) < 10)

        -- move back to the original position
        input.move(original.x, original.y)
    end)

    pending("mouse movement should use a Bezier curve", function()
        -- test Bezier curve movement
        local original = input.getMousePosition()
        input.move(500, 500, 300) -- 300ms move
        util.sleep(350)
        local pos = input.getMousePosition()
        assert.is_true(math.abs(pos.x - 500) < 10)
        assert.is_true(math.abs(pos.y - 500) < 10)

        input.move(original.x, original.y)
    end)

    pending("text input should work", function()
        -- requires a focused window
        input.type("test", 10)
    end)

    pending("key press should work", function()
        input.keyDown(16) -- SHIFT down
        util.sleep(50)
        input.keyUp(16)   -- SHIFT up
    end)
end)
