-- security module unit tests

describe("security module", function()
    it("should be able to get the security config", function()
        local config = security.getConfig()

        assert.is_not_nil(config)
        assert.is_boolean(config.enableAntiDetection)
        assert.is_number(config.clickJitter)
        assert.is_number(config.moveJitter)
    end)

    it("should be able to set the security config", function()
        local original = security.getConfig()

        local newConfig = {
            enableAntiDetection = true,
            clickJitter = 5,
            moveJitter = 10,
            randomDelay = {min = 50, max = 150}
        }

        security.setConfig(newConfig)
        local current = security.getConfig()

        assert.is_equal(newConfig.clickJitter, current.clickJitter)
        assert.is_equal(newConfig.moveJitter, current.moveJitter)

        -- restore the original config
        security.setConfig(original)
    end)

    it("should be able to get the random delay", function()
        local delay = security.getRandomDelay()
        assert.is_not_nil(delay)
        assert.is_not_nil(delay.min)
        assert.is_not_nil(delay.max)
        assert.is_true(delay.min >= 0)
        assert.is_true(delay.max >= delay.min)
    end)

    it("should be able to set the random delay", function()
        security.setRandomDelay(100, 200)
        local delay = security.getRandomDelay()
        assert.is_equal(100, delay.min)
        assert.is_equal(200, delay.max)
    end)

    it("should be able to get the random offset", function()
        local offset = security.getRandomOffset()
        assert.is_not_nil(offset)
        assert.is_not_nil(offset.x)
        assert.is_not_nil(offset.y)
    end)

    it("should be able to get click jitter", function()
        local jitter = security.getClickJitter()
        assert.is_not_nil(jitter)
        assert.is_not_nil(jitter.x)
        assert.is_not_nil(jitter.y)
    end)

    it("should be able to detect a debugger", function()
        local isPresent = security.isDebuggerPresent()
        assert.is_boolean(isPresent)
    end)

    it("should be able to detect a VM", function()
        local isVM = security.isRunningInVM()
        assert.is_boolean(isVM)
    end)

    it("should be able to verify integrity", function()
        local valid = security.verifyIntegrity()
        assert.is_boolean(valid)
    end)

    it("should be able to hash a string", function()
        local hash = security.hashString("test")
        assert.is_string(hash)
        assert.is_true(#hash > 0)

        -- the same input should produce the same hash
        local hash2 = security.hashString("test")
        assert.is_equal(hash, hash2)

        -- different inputs should produce different hashes
        local hash3 = security.hashString("different")
        assert.is_not_equal(hash, hash3)
    end)

    it("should be able to encrypt a string", function()
        local encrypted = security.encryptString("secret")
        assert.is_string(encrypted)
        assert.is_not_equal("secret", encrypted)
    end)

    it("should be able to decrypt a string", function()
        local original = "secret"
        local encrypted = security.encryptString(original)
        local decrypted = security.decryptString(encrypted)

        assert.is_equal(original, decrypted)
    end)

    it("should be able to generate a random string", function()
        local random = security.generateRandomString(16)
        assert.is_string(random)
        assert.is_equal(16, #random)

        -- multiple generations should differ
        local random2 = security.generateRandomString(16)
        assert.is_not_equal(random, random2)
    end)

    it("should be able to filter sensitive information", function()
        local input = "password=secret123&token=abc123"
        local filtered = security.filterSensitive(input)

        assert.is_string(filtered)
        assert.is_not_equal(input, filtered)
        assert.is_true(filtered:find("password") == nil or filtered:find("secret") == nil)
    end)
end)
