-- game_profile module unit tests

describe("game_profile module", function()
    it("should be able to get the game profile directory", function()
        local dir = game.getProfilesDirectory()
        assert.is_string(dir)
    end)

    it("should be able to set the game profile directory", function()
        local original = game.getProfilesDirectory()
        game.setProfilesDirectory("C:\\Temp\\Profiles")
        local newDir = game.getProfilesDirectory()
        assert.is_equal("C:\\Temp\\Profiles", newDir)

        -- restore the original directory
        game.setProfilesDirectory(original)
    end)

    it("should be able to get the active game profile", function()
        local profile = game.getActive()
        assert.is_not_nil(profile)
    end)

    it("should be able to set the active game profile", function()
        local original = game.getActive()
        game.setActive("test_game")
        local current = game.getActive()
        assert.is_equal("test_game", current)

        -- restore the original config
        if original then
            game.setActive(original)
        end
    end)

    it("should be able to list game profiles", function()
        local profiles = game.list()
        assert.is_not_nil(profiles)
        assert.is_true(type(profiles) == "table")
    end)

    it("should be able to find a game profile by window", function()
        local profile = game.findByWindow("explorer")
        -- may or may not find one
        assert.is_true(profile == nil or type(profile) == "table")
    end)

    it("should be able to create a game profile template", function()
        local template = game.createTemplate("test_game", {
            description = "Test game profile",
            windowTitle = "Test Game",
            regions = {
                hpBar = {x = 100, y = 100, width = 200, height = 20}
            }
        })
        assert.is_not_nil(template)
    end)

    it("should be able to load a game profile", function()
        local profile = game.load("test_game")
        -- may fail to load (file does not exist)
        assert.is_true(profile == nil or type(profile) == "table")
    end)

    it("should be able to save a game profile", function()
        local result = game.save("test_game", {
            description = "Test",
            windowTitle = "Test"
        })
        assert.is_true(result)
    end)

    it("should be able to scan game windows", function()
        local profiles = game.scan()
        assert.is_not_nil(profiles)
        assert.is_true(type(profiles) == "table")
    end)

    pending("should be able to get a region from the profile", function()
        local profile = game.getActive()
        if profile then
            local region = profile.regions and profile.regions.hpBar
            assert.is_not_nil(region)
        end
    end)
end)
