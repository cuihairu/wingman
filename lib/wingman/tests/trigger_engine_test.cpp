#include <gtest/gtest.h>
#include "wingman/trigger_engine.hpp"
#include <fstream>
#include <filesystem>
#include <random>

using namespace wingman;

namespace {

// Constant within a process but unique across processes (random_device): a fixed path would be
// removed concurrently by another process under ctest --parallel (TearDown reports No such file or directory)
const std::filesystem::path& triggerTestDir() {
    static const auto dir = std::filesystem::temp_directory_path() /
        ("wingman_trigger_test_" + std::to_string(std::random_device{}()));
    return dir;
}

std::string writeTempLua(const std::string& content, const std::string& name) {
    const auto& dir = triggerTestDir();
    std::filesystem::create_directories(dir);
    auto path = dir / name;
    std::ofstream f(path);
    f << content;
    f.close();
    return path.string();
}

#ifndef WINGMAN_HAS_LUA
#define SKIP_IF_LUA_UNAVAILABLE() \
    GTEST_SKIP() << "Lua trigger loading requires WINGMAN_HAS_LUA"
#else
#define SKIP_IF_LUA_UNAVAILABLE() do {} while (false)
#endif

} // namespace

class TriggerEngineLuaTest : public ::testing::Test {
protected:
    void TearDown() override {
        engine.stop();
        // Clean up temp files
        std::error_code ec;
        std::filesystem::remove_all(triggerTestDir(), ec);
    }

    TriggerEngine engine;
};

TEST_F(TriggerEngineLuaTest, LoadColorTrigger) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "color_trigger",
        enabled = true,
        condition = {
            type = "pixel",
            value = "0xFF0000",
            region = {x=10, y=20, width=100, height=100},
            tolerance = 10,
            interval = 500,
            enabled = true
        },
        actions = {
            { type = "click", x = 50, y = 50, delay = 100 }
        },
        cooldown = 1000
    }
}
)";
    auto path = writeTempLua(lua, "color_trigger.lua");
    EXPECT_TRUE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, LoadImageTrigger) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "image_trigger",
        enabled = true,
        oneShot = true,
        condition = {
            type = "image",
            value = "button.png",
            region = {10, 20, 100, 100},
            tolerance = 5,
            interval = 200,
            enabled = true
        },
        actions = {
            { type = "key", value = "Enter", delay = 50 }
        },
        cooldown = 500
    }
}
)";
    auto path = writeTempLua(lua, "image_trigger.lua");
    EXPECT_TRUE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, LoadMultipleTriggers) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "trigger1",
        enabled = true,
        condition = {
            type = "ColorFound",
            color = "0x00FF00",
            region = {x=0, y=0, width=800, height=600},
            tolerance = 15,
            interval = 100,
            enabled = true
        },
        actions = {
            { type = "KeyPress", value = "Space" }
        },
        cooldown = 500
    },
    {
        name = "trigger2",
        enabled = true,
        condition = {
            type = "ImageFound",
            value = "icon.png",
            enabled = true
        },
        actions = {
            { type = "Click", x = 100, y = 200 }
        },
        cooldown = 1000
    }
}
)";
    auto path = writeTempLua(lua, "multi_trigger.lua");
    EXPECT_TRUE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, LoadWithAllActionTypes) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "all_actions",
        enabled = true,
        condition = {
            type = "TimeElapsed",
            interval = 1000,
            enabled = true
        },
        actions = {
            { type = "key", value = "A" },
            { type = "click", x = 10, y = 20 },
            { type = "macro", value = "script.lua" },
            { type = "Type", value = "hello" },
            { type = "Log", value = "log message" },
            { type = "Delay", value = "100" }
        },
        cooldown = 2000
    }
}
)";
    auto path = writeTempLua(lua, "all_actions.lua");
    EXPECT_TRUE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, LoadWithWindowTriggerTypes) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "window_open",
        enabled = true,
        condition = {
            type = "WindowOpened",
            value = "Notepad",
            enabled = true
        },
        actions = {
            { type = "ShowMessage", value = "Window opened!" }
        }
    },
    {
        name = "window_close",
        enabled = true,
        condition = {
            type = "WindowClosed",
            value = "Notepad",
            enabled = true
        },
        actions = {
            { type = "ShowMessage", value = "Window closed!" }
        }
    },
    {
        name = "process_start",
        enabled = true,
        condition = {
            type = "ProcessStarted",
            value = "notepad.exe",
            enabled = true
        },
        actions = {
            { type = "PlayAudio", value = "alert.wav" }
        }
    },
    {
        name = "process_stop",
        enabled = true,
        condition = {
            type = "ProcessStopped",
            value = "notepad.exe",
            enabled = true
        },
        actions = {
            { type = "Log", value = "Process stopped" }
        }
    }
}
)";
    auto path = writeTempLua(lua, "window_triggers.lua");
    EXPECT_TRUE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, LoadWithColorLostAndPixelChanged) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "color_lost",
        enabled = true,
        condition = {
            type = "ColorLost",
            value = "0xFF0000",
            region = {x=0, y=0, width=100, height=100},
            enabled = true
        },
        actions = {
            { type = "Log", value = "Color lost" }
        }
    },
    {
        name = "pixel_changed",
        enabled = true,
        condition = {
            type = "PixelChanged",
            region = {x=10, y=10, width=50, height=50},
            tolerance = 20,
            enabled = true
        },
        actions = {
            { type = "Log", value = "Pixel changed" }
        }
    },
    {
        name = "hotkey",
        enabled = true,
        condition = {
            type = "HotkeyPressed",
            value = "F5",
            enabled = true
        },
        actions = {
            { type = "StopScript" }
        }
    }
}
)";
    auto path = writeTempLua(lua, "color_lost.lua");
    EXPECT_TRUE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, LoadWithImageLost) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "image_lost",
        enabled = true,
        condition = {
            type = "ImageLost",
            value = "target.png",
            region = {x=0, y=0, width=640, height=480},
            enabled = true
        },
        actions = {
            { type = "PauseScript" }
        }
    }
}
)";
    auto path = writeTempLua(lua, "image_lost.lua");
    EXPECT_TRUE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, LoadDisabledTrigger) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "disabled_trigger",
        enabled = false,
        condition = {
            type = "ColorFound",
            value = "0xFF0000",
            enabled = false
        },
        actions = {
            { type = "Log", value = "should not fire" }
        }
    }
}
)";
    auto path = writeTempLua(lua, "disabled.lua");
    EXPECT_TRUE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, LoadTriggerWithActionTable) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "single_action",
        enabled = true,
        condition = {
            type = "ColorFound",
            value = "0xFF0000",
            enabled = true
        },
        action = {
            type = "click",
            x = 100,
            y = 200,
            delay = 50
        }
    }
}
)";
    auto path = writeTempLua(lua, "single_action.lua");
    EXPECT_TRUE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, SkipTriggerWithUnknownConditionType) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "unknown_cond",
        enabled = true,
        condition = {
            type = "UnknownType",
            value = "test",
            enabled = true
        },
        actions = {
            { type = "Log", value = "test" }
        }
    }
}
)";
    auto path = writeTempLua(lua, "unknown_cond.lua");
    EXPECT_TRUE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, SkipTriggerWithUnknownActionType) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "unknown_action",
        enabled = true,
        condition = {
            type = "ColorFound",
            value = "0xFF0000",
            enabled = true
        },
        actions = {
            { type = "UnknownAction", value = "test" }
        }
    }
}
)";
    auto path = writeTempLua(lua, "unknown_action.lua");
    EXPECT_TRUE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, SkipTriggerWithNoActions) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "no_actions",
        enabled = true,
        condition = {
            type = "ColorFound",
            value = "0xFF0000",
            enabled = true
        }
    }
}
)";
    auto path = writeTempLua(lua, "no_actions.lua");
    EXPECT_TRUE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, LoadWithKeyField) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "key_field",
        enabled = true,
        condition = {
            type = "TimeElapsed",
            interval = 500,
            enabled = true
        },
        actions = {
            { type = "key", key = "F1" }
        }
    }
}
)";
    auto path = writeTempLua(lua, "key_field.lua");
    EXPECT_TRUE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, LoadInvalidLuaReturnsFalse) {
    SKIP_IF_LUA_UNAVAILABLE();
    auto path = writeTempLua("this is not valid lua!!", "invalid.lua");
    EXPECT_FALSE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, LoadNoTriggersTableReturnsFalse) {
    SKIP_IF_LUA_UNAVAILABLE();
    auto path = writeTempLua("other_var = 42", "no_table.lua");
    EXPECT_FALSE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, LoadNonTableTriggersReturnsFalse) {
    SKIP_IF_LUA_UNAVAILABLE();
    auto path = writeTempLua("triggers = \"not a table\"", "non_table.lua");
    EXPECT_FALSE(engine.loadFromLua(path));
}

TEST_F(TriggerEngineLuaTest, EnableDisableByNameAfterLoad) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "my_trigger",
        enabled = true,
        condition = {
            type = "ColorFound",
            value = "0xFF0000",
            enabled = true
        },
        actions = {
            { type = "Log", value = "test" }
        }
    }
}
)";
    auto path = writeTempLua(lua, "enable_disable.lua");
    ASSERT_TRUE(engine.loadFromLua(path));

    EXPECT_TRUE(engine.enableTrigger("my_trigger"));
    EXPECT_TRUE(engine.disableTrigger("my_trigger"));
    EXPECT_FALSE(engine.enableTrigger("nonexistent"));
    EXPECT_FALSE(engine.disableTrigger("nonexistent"));
}

TEST_F(TriggerEngineLuaTest, GetStatsAfterLoad) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "stat_trigger1",
        enabled = true,
        condition = {
            type = "ColorFound",
            value = "0xFF0000",
            enabled = true
        },
        actions = {
            { type = "Log", value = "test" }
        }
    },
    {
        name = "stat_trigger2",
        enabled = true,
        condition = {
            type = "ImageFound",
            value = "img.png",
            enabled = true
        },
        actions = {
            { type = "Log", value = "test" }
        }
    }
}
)";
    auto path = writeTempLua(lua, "stats.lua");
    ASSERT_TRUE(engine.loadFromLua(path));

    auto stats = engine.getStats();
    EXPECT_EQ(stats.totalTriggers, 2u);
    EXPECT_EQ(stats.enabledTriggers, 2u);
}

// ========== Start/Stop ==========

TEST_F(TriggerEngineLuaTest, StartStopDoesNotCrash) {
    EXPECT_NO_THROW(engine.start());
    EXPECT_TRUE(engine.isRunning());
    EXPECT_NO_THROW(engine.stop());
    EXPECT_FALSE(engine.isRunning());
}

TEST_F(TriggerEngineLuaTest, StartTwiceReturnsTrue) {
    engine.start();
    EXPECT_TRUE(engine.start());  // second call is no-op
    engine.stop();
}

TEST_F(TriggerEngineLuaTest, StopWhenNotRunningIsNoOp) {
    EXPECT_FALSE(engine.isRunning());
    EXPECT_NO_THROW(engine.stop());
    EXPECT_FALSE(engine.isRunning());
}

TEST_F(TriggerEngineLuaTest, LoadFromYAMLReturnsFalse) {
    auto path = writeTempLua("test: yaml", "test.yaml");
    EXPECT_FALSE(engine.loadFromYAML(path));
}

TEST_F(TriggerEngineLuaTest, LoadFromNonexistentFileReturnsFalse) {
    EXPECT_FALSE(engine.loadFromLua("/nonexistent/triggers.lua"));
}

TEST_F(TriggerEngineLuaTest, StartAfterLoadDoesNotCrash) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "start_test",
        enabled = true,
        condition = {
            type = "TimeElapsed",
            interval = 1000,
            enabled = true
        },
        actions = {
            { type = "Log", value = "tick" }
        }
    }
}
)";
    auto path = writeTempLua(lua, "start_test.lua");
    ASSERT_TRUE(engine.loadFromLua(path));
    EXPECT_NO_THROW(engine.start());
    EXPECT_NO_THROW(engine.stop());
}

TEST_F(TriggerEngineLuaTest, StatsAfterStartStop) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "stats_trigger",
        enabled = true,
        condition = {
            type = "ColorFound",
            value = "0xFF0000",
            enabled = true
        },
        actions = {
            { type = "Log", value = "test" }
        }
    }
}
)";
    auto path = writeTempLua(lua, "stats_ss.lua");
    ASSERT_TRUE(engine.loadFromLua(path));

    auto stats = engine.getStats();
    EXPECT_EQ(stats.totalTriggers, 1u);
    EXPECT_EQ(stats.enabledTriggers, 1u);
    EXPECT_EQ(stats.totalTriggered, 0u);
}

TEST_F(TriggerEngineLuaTest, EnableDisableMultipleTriggers) {
    SKIP_IF_LUA_UNAVAILABLE();
    std::string lua = R"(
triggers = {
    {
        name = "trig_a",
        enabled = true,
        condition = { type = "ColorFound", value = "0xFF0000", enabled = true },
        actions = { { type = "Log", value = "a" } }
    },
    {
        name = "trig_b",
        enabled = true,
        condition = { type = "ColorFound", value = "0x00FF00", enabled = true },
        actions = { { type = "Log", value = "b" } }
    }
}
)";
    auto path = writeTempLua(lua, "multi_enable.lua");
    ASSERT_TRUE(engine.loadFromLua(path));

    EXPECT_TRUE(engine.disableTrigger("trig_a"));
    EXPECT_TRUE(engine.enableTrigger("trig_a"));
    EXPECT_TRUE(engine.disableTrigger("trig_b"));
    EXPECT_TRUE(engine.enableTrigger("trig_b"));
}

// ========== TriggerEngine Construction ==========

TEST(TriggerEngineBasicTest, DefaultConstruction) {
    TriggerEngine engine;
    EXPECT_FALSE(engine.isRunning());
}

TEST(TriggerEngineBasicTest, LoadFromLuaWithoutLuaSupport) {
    TriggerEngine engine;
    // Without WINGMAN_HAS_LUA, loadFromLua should return false
    // and log an error
    EXPECT_FALSE(engine.loadFromLua("/any/path.lua"));
}

TEST(TriggerEngineBasicTest, LoadFromYAMLNotImplemented) {
    TriggerEngine engine;
    EXPECT_FALSE(engine.loadFromYAML("/any/path.yaml"));
}
