-- recorder module unit tests

describe("recorder module", function()
    it("should check recording state", function()
        -- should not be recording before recording starts
        assert.is_false(recorder.isRecording())
    end)

    pending("should be able to start recording", function()
        recorder.start()
        assert.is_true(recorder.isRecording())
    end)

    pending("should be able to stop recording", function()
        recorder.start()
        util.sleep(100)
        recorder.stop()
        assert.is_false(recorder.isRecording())
    end)

    pending("should be able to save a recording", function()
        recorder.start()
        util.sleep(100)
        recorder.stop()
        local result = recorder.save("test_macro")
        assert.is_true(result)
    end)

    pending("should be able to play a macro", function()
        recorder.save("test_macro")
        local result = recorder.play("test_macro", 100, 1)
        assert.is_true(result)
    end)

    pending("should be able to play a macro at different speeds", function()
        recorder.save("test_macro")

        -- 50% speed
        recorder.play("test_macro", 50, 1)
        util.sleep(500)

        -- 200% speed
        recorder.play("test_macro", 200, 1)
    end)

    pending("should be able to loop a macro", function()
        recorder.save("test_macro")
        -- this plays continuously and needs a manual stop
        -- recorder.play("test_macro", 100, 0)
    end)

    pending("should be able to get recording stats", function()
        recorder.start()
        util.sleep(100)
        recorder.stop()

        local stats = recorder.getStats()
        assert.is_not_nil(stats)
        assert.is_not_nil(stats.events)
        assert.is_not_nil(stats.duration)
    end)

    pending("should be able to clear a recording", function()
        recorder.start()
        util.sleep(100)
        recorder.stop()
        recorder.clear()
        local stats = recorder.getStats()
        assert.is_equal(0, stats.events)
    end)
end)
