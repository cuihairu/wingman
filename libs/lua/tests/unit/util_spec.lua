-- util module unit tests

describe("util module", function()
    it("should be able to sleep for the specified time", function()
        local start = util.getTime()
        util.sleep(100)
        local elapsed = util.getTime() - start
        assert.is_true(elapsed >= 90) -- allow some tolerance
    end)

    it("should be able to get the current timestamp", function()
        local time = util.getTime()
        assert.is_number(time)
        assert.is_true(time > 0)
    end)

    it("should be able to get date and time", function()
        local datetime = util.getDateTime()
        assert.is_not_nil(datetime)
        assert.is_not_nil(datetime.year)
        assert.is_not_nil(datetime.month)
        assert.is_not_nil(datetime.day)
    end)

    it("should be able to format date and time", function()
        local formatted = util.formatDateTime("%Y-%m-%d %H:%M:%S")
        assert.is_string(formatted)
        assert.is_true(#formatted > 0)
    end)

    it("should be able to log a message", function()
        util.log("INFO", "Test log message")
        assert.is_true(true) -- should not throw
    end)

    it("should be able to log at different levels", function()
        util.log("DEBUG", "Debug message")
        util.log("INFO", "Info message")
        util.log("WARN", "Warning message")
        util.log("ERROR", "Error message")
        assert.is_true(true)
    end)
end)
