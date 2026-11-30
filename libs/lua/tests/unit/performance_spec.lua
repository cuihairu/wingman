-- performance module unit tests

describe("performance module", function()
    it("should be able to get the performance config", function()
        local config = performance.getConfig()

        assert.is_not_nil(config)
        assert.is_boolean(config.enableImageCache)
        assert.is_number(config.maxCacheSize)
        assert.is_boolean(config.enableParallelProcessing)
    end)

    it("should be able to set the performance config", function()
        local original = performance.getConfig()

        local newConfig = {
            enableImageCache = true,
            maxCacheSize = 100,
            enableParallelProcessing = true,
            numThreads = 4
        }

        performance.setConfig(newConfig)
        local current = performance.getConfig()

        assert.is_equal(newConfig.maxCacheSize, current.maxCacheSize)

        -- restore the original config
        performance.setConfig(original)
    end)

    it("should be able to get the cache size", function()
        local size = performance.getCacheSize()
        assert.is_number(size)
        assert.is_true(size >= 0)
    end)

    it("should be able to clear the cache", function()
        performance.clearCache()
        local size = performance.getCacheSize()
        assert.is_equal(0, size)
    end)

    it("should be able to preload an image", function()
        -- test preloading a nonexistent image (should not throw)
        performance.preloadImage("nonexistent.png")
        assert.is_true(true)
    end)

    it("should be able to get cache stats", function()
        local stats = performance.getStats()

        assert.is_not_nil(stats)
        assert.is_number(stats.totalCaptures)
        assert.is_number(stats.totalColorSearches)
        assert.is_number(stats.totalImageSearches)
        assert.is_number(stats.cacheHits)
        assert.is_number(stats.cacheMisses)
    end)

    it("should be able to reset stats", function()
        performance.resetStats()
        local stats = performance.getStats()

        assert.is_equal(0, stats.totalCaptures)
        assert.is_equal(0, stats.totalColorSearches)
        assert.is_equal(0, stats.totalImageSearches)
    end)

    it("should be able to get the average capture time", function()
        local stats = performance.getStats()
        assert.is_number(stats.avgCaptureTime)
    end)

    it("should be able to get the average color search time", function()
        local stats = performance.getStats()
        assert.is_number(stats.avgColorSearchTime)
    end)

    it("should be able to get the average image search time", function()
        local stats = performance.getStats()
        assert.is_number(stats.avgImageSearchTime)
    end)

    it("should be able to run parallel color searches", function()
        local results = performance.parallelFindColors(0xFF0000, {x=0, y=0, width=1920, height=1080}, 10, 100)

        assert.is_not_nil(results)
        assert.is_true(type(results) == "table")
    end)

    it("should be able to run batch image searches", function()
        local imagePaths = {"test1.png", "test2.png"}
        local results = performance.findMultipleImages(imagePaths, {x=0, y=0, width=1920, height=1080}, 0.8)

        assert.is_not_nil(results)
        assert.is_true(type(results) == "table")
    end)

    it("should be able to find multiple colors", function()
        local colors = {
            {r=255, g=0, b=0},
            {r=0, g=255, b=0},
            {r=0, g=0, b=255}
        }

        local results = performance.parallelFindMultipleColors(colors, {x=0, y=0, width=100, height=100}, 10, 5)

        assert.is_not_nil(results)
        assert.is_true(type(results) == "table")
        assert.is_equal(#colors, #results)
    end)
end)
