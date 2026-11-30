-- Wingman integration test example

describe("Screen and input integration tests", function()
    it("should fully execute the screen capture flow", function()
        -- Get screen size
        local width = screen.getScreenWidth()
        local height = screen.getScreenHeight()

        assert.is_true(width > 0)
        assert.is_true(height > 0)

        -- Screen capture (if implemented)
        -- local bitmap = screen.capture()
        -- assert.is_not_nil(bitmap)
    end)

    it("should move the mouse and get its position", function()
        local original = input.getMousePosition()

        -- Move to (100, 100)
        input.move(100, 100)
        util.sleep(100)  -- wait for the move to complete

        local pos = input.getMousePosition()
        -- allow some tolerance
        assert.is_true(math.abs(pos.x - 100) < 10)
        assert.is_true(math.abs(pos.y - 100) < 10)

        -- Move back to the original position
        input.move(original.x, original.y)
    end)
end)

describe("Window management integration tests", function()
    it("should get and operate the foreground window", function()
        local hwnd = window.getForeground()
        assert.is_not_nil(hwnd)

        local title = window.getTitle(hwnd)
        assert.is_string(title)

        local bounds = window.getBounds(hwnd)
        assert.is_not_nil(bounds)
        assert.is_true(bounds.width > 0)
        assert.is_true(bounds.height > 0)
    end)
end)

describe("Automation flow integration tests", function()
    it("should execute a simple automation task", function()
        -- Get system info
        local cpu = system.getCpuInfo()
        local mem = system.getMemoryInfo()

        assert.is_not_nil(cpu)
        assert.is_not_nil(mem)

        -- Cache info using the KV store
        local cacheKey = "system_cache_" .. os.time()
        kv.set(cacheKey, json.encode({
            cpuCores = cpu.cores,
            memTotal = mem.total,
            timestamp = util.getTime()
        }))

        local cached = kv.get(cacheKey)
        assert.is_not_nil(cached)

        local data = json.decode(cached)
        assert.is_equal(cpu.cores, data.cpuCores)

        -- Clean up
        kv.del(cacheKey)
    end)
end)

describe("HTTP communication integration tests", function()
    pending("communicate with a local server", function()
        -- needs a local server started first
        local resp = http.post("http://localhost:8080/api/test", json.encode({
            action = "ping"
        }))

        assert.is_not_nil(resp)
        assert.is_equal(200, resp.status)
    end)
end)
