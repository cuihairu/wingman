-- Wingman unit test example
-- Uses the busted test framework

describe("screen module", function()
    it("should be able to get the screen size", function()
        local width = screen.getScreenWidth()
        local height = screen.getScreenHeight()

        assert.is_number(width)
        assert.is_number(height)
        assert.is_true(width > 0)
        assert.is_true(height > 0)
    end)

    it("should be able to get a pixel color", function()
        local color = screen.getPixel(0, 0)

        assert.is_not_nil(color)
        assert.is_number(color.r)
        assert.is_number(color.g)
        assert.is_number(color.b)
    end)

    pending("find color feature", function()
        -- requires a specific color on screen
        local found, x, y = screen.findColor(0xFF0000, 0, 0, 1920, 1080, 10)
        assert.is_boolean(found)
    end)
end)

describe("input module", function()
    it("should be able to get the mouse position", function()
        local pos = input.getMousePosition()

        assert.is_not_nil(pos)
        assert.is_number(pos.x)
        assert.is_number(pos.y)
    end)

    it("should be able to detect key state", function()
        -- the VK code for the SHIFT key is 16
        local isDown = input.isKeyDown(16)
        assert.is_boolean(isDown)
    end)
end)

describe("window module", function()
    it("should be able to get the foreground window", function()
        local hwnd = window.getForeground()
        assert.is_not_nil(hwnd)
    end)

    pending("find window feature", function()
        -- requires a real window to exist
        local hwnd = window.find("explorer")
        -- assert.is_not_nil(hwnd)
    end)
end)

describe("process module", function()
    it("should be able to find the current process", function()
        -- on Windows, every system has an svchost process
        local pid = process.find("svchost.exe")
        assert.is_not_nil(pid)
    end)

    it("should be able to list processes", function()
        local pid = process.find("svchost.exe")
        if pid ~= 0 then
            local path = process.getPath(pid)
            assert.is_string(path)
        end
    end)
end)

describe("system module", function()
    it("should be able to get CPU info", function()
        local cpu = system.getCpuInfo()

        assert.is_not_nil(cpu)
        assert.is_string(cpu.vendor)
        assert.is_string(cpu.brand)
        assert.is_number(cpu.cores)
        assert.is_true(cpu.cores > 0)
    end)

    it("should be able to get memory info", function()
        local mem = system.getMemoryInfo()

        assert.is_not_nil(mem)
        assert.is_number(mem.total)
        assert.is_number(mem.available)
        assert.is_true(mem.total > 0)
    end)

    it("should be able to get OS info", function()
        local os = system.getOsInfo()

        assert.is_not_nil(os)
        assert.is_string(os.platform)
        assert.is_equal("Windows", os.platform)
    end)
end)

describe("http module", function()
    pending("HTTP GET request", function()
        local resp = http.get("https://httpbin.org/get")

        assert.is_not_nil(resp)
        assert.is_number(resp.status)
        assert.is_equal(200, resp.status)
        assert.is_true(resp.success)
    end)

    pending("HTTP POST request", function()
        local resp = http.post("https://httpbin.org/post", '{"test": true}')

        assert.is_not_nil(resp)
        assert.is_equal(200, resp.status)
    end)
end)

describe("json module", function()
    it("should be able to parse a JSON string", function()
        local data = json.decode('{"name": "test", "value": 123}')

        assert.is_not_nil(data)
        assert.is_equal("test", data.name)
        assert.is_equal(123, data.value)
    end)

    it("should be able to serialize to JSON", function()
        local obj = {name = "test", value = 123}
        local str = json.encode(obj)

        assert.is_string(str)
        assert.is_true(str:find('"name"') ~= nil)
    end)
end)

describe("kv module", function()
    local testKey = "test_key_" .. os.time()

    it("should be able to set and get a value", function()
        kv.set(testKey, "test_value")
        local value = kv.get(testKey)

        assert.is_equal("test_value", value)
    end)

    it("should be able to check whether a key exists", function()
        kv.set(testKey .. "_exists", "value")
        local exists = kv.exists(testKey .. "_exists")

        assert.is_true(exists)
    end)

    it("should be able to delete a key", function()
        kv.set(testKey .. "_del", "value")
        kv.del(testKey .. "_del")
        local exists = kv.exists(testKey .. "_del")

        assert.is_false(exists)
    end)

    it("should support hash operations", function()
        local hash = testKey .. "_hash"
        kv.hset(hash, "field1", "value1")
        kv.hset(hash, "field2", "value2")

        local value1 = kv.hget(hash, "field1")
        local all = kv.hgetall(hash)

        assert.is_equal("value1", value1)
        assert.is_equal("value2", all.field2)
    end)

    it("should support list operations", function()
        local list = testKey .. "_list"
        kv.lpush(list, "item1")
        kv.lpush(list, "item2")

        local len = kv.llen(list)
        local item1 = kv.lpop(list)

        assert.is_equal(2, len)
        assert.is_equal("item2", item1)
    end)

    -- clean up test keys
    teardown(function()
        kv.del(testKey)
        kv.del(testKey .. "_exists")
        kv.del(testKey .. "_del")
        kv.del(testKey .. "_hash")
        kv.del(testKey .. "_list")
    end)
end)
