-- script module unit tests

describe("script module", function()
    it("should be able to list scripts", function()
        local scripts = script.list()
        assert.is_not_nil(scripts)
        assert.is_true(type(scripts) == "table")
    end)

    it("should be able to get script state", function()
        local scripts = script.list()
        if #scripts > 0 then
            local state = script.getState(scripts[1])
            assert.is_not_nil(state)
            assert.is_string(state)
        end
    end)

    it("should be able to check whether a script is running", function()
        local scripts = script.list()
        if #scripts > 0 then
            local running = script.isRunning(scripts[1])
            assert.is_boolean(running)
        end
    end)

    it("should be able to get script config", function()
        local scripts = script.list()
        if #scripts > 0 then
            local config = script.getConfig(scripts[1])
            assert.is_not_nil(config)
        end
    end)

    it("should be able to set script config", function()
        local testScript = "test_script"
        script.setConfig(testScript, {autoReload = true})
        local config = script.getConfig(testScript)
        assert.is_not_nil(config)
    end)

    it("should be able to set an environment variable", function()
        script.setEnv("TEST_VAR", "test_value")
        local value = script.getEnv("TEST_VAR")
        assert.is_equal("test_value", value)
    end)

    it("should be able to get a nonexistent environment variable", function()
        local value = script.getEnv("NONEXISTENT_VAR")
        assert.is_equal("", value)
    end)

    it("should be able to enable auto-reload", function()
        local testScript = "test_script"
        script.setAutoReload(testScript, true)
        assert.is_true(true) -- should not throw
    end)

    it("should be able to enable global auto-reload", function()
        script.setGlobalAutoReload(true)
        assert.is_true(true) -- should not throw
    end)

    pending("should be able to load a script", function()
        local result = script.load("test", "scripts/examples/hello.lua")
        assert.is_true(result)
    end)

    pending("should be able to unload a script", function()
        script.load("test", "scripts/examples/hello.lua")
        local result = script.unload("test")
        assert.is_true(result)
    end)

    pending("should be able to reload a script", function()
        script.load("test", "scripts/examples/hello.lua")
        local result = script.reload("test")
        assert.is_true(result)
    end)

    pending("should be able to run a script", function()
        script.load("test", "scripts/examples/hello.lua")
        local result = script.run("test")
        assert.is_true(result)
    end)

    pending("should be able to stop a script", function()
        script.load("test", "scripts/examples/hello.lua")
        script.run("test")
        local result = script.stop("test")
        assert.is_true(result)
    end)

    pending("should be able to pause a script", function()
        script.load("test", "scripts/examples/hello.lua")
        script.run("test")
        local result = script.pause("test")
        assert.is_true(result)
    end)

    pending("should be able to resume a script", function()
        script.load("test", "scripts/examples/hello.lua")
        script.run("test")
        script.pause("test")
        local result = script.resume("test")
        assert.is_true(result)
    end)
end)
