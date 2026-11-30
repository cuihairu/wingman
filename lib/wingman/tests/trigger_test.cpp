#include <gtest/gtest.h>
#include "wingman/trigger.hpp"
#include "wingman/trigger_engine.hpp"
#include "wingman/event.hpp"
#include <spdlog/sinks/stdout_color_sinks.h>
#include <mutex>
#include <thread>
#include <chrono>

using namespace wingman;

class TriggerTest : public ::testing::Test {
protected:
    void SetUp() override {
        // Use default logger instead of creating a new one
        manager = std::make_unique<TriggerManager>();
    }

    void TearDown() override {
        manager->stop();
        manager.reset();
    }

    std::unique_ptr<TriggerManager> manager;
};

// ========== TriggerManager Basic Functionality ==========

TEST_F(TriggerTest, AddTrigger) {
    TriggerConfig config;
    config.name = "test_trigger";
    config.condition.type = TriggerType::TimeElapsed;
    config.condition.interval = 100;
    config.condition.enabled = true;
    config.cooldown = 1000;
    config.enabled = true;
    config.oneShot = false;

    size_t id = manager->add(config);

    EXPECT_GT(id, 0);
    EXPECT_EQ(manager->getTriggerCount(), 1);
    EXPECT_TRUE(manager->hasTrigger(id));
}

TEST_F(TriggerTest, RemoveTrigger) {
    TriggerConfig config;
    config.name = "to_remove";
    config.condition.type = TriggerType::TimeElapsed;
    config.condition.interval = 100;
    config.condition.enabled = true;
    config.cooldown = 1000;
    config.enabled = true;

    size_t id = manager->add(config);
    EXPECT_EQ(manager->getTriggerCount(), 1);

    manager->remove(id);
    EXPECT_EQ(manager->getTriggerCount(), 0);
    EXPECT_FALSE(manager->hasTrigger(id));
}

TEST_F(TriggerTest, EnableDisableTrigger) {
    TriggerConfig config;
    config.name = "toggle_test";
    config.condition.type = TriggerType::TimeElapsed;
    config.condition.interval = 100;
    config.condition.enabled = true;
    config.cooldown = 1000;
    config.enabled = true;

    size_t id = manager->add(config);

    EXPECT_TRUE(manager->isRunning(id));

    manager->disable(id);
    EXPECT_FALSE(manager->isRunning(id));

    manager->enable(id);
    EXPECT_TRUE(manager->isRunning(id));
}

TEST_F(TriggerTest, UpdateTrigger) {
    TriggerConfig config;
    config.name = "update_test";
    config.condition.type = TriggerType::TimeElapsed;
    config.condition.interval = 100;
    config.condition.enabled = true;
    config.cooldown = 1000;
    config.enabled = true;

    size_t id = manager->add(config);

    TriggerConfig newConfig = config;
    newConfig.name = "updated_trigger";
    newConfig.cooldown = 2000;

    EXPECT_TRUE(manager->update(id, newConfig));

    auto retrieved = manager->getTriggerConfig(id);
    ASSERT_TRUE(retrieved.has_value());
    EXPECT_EQ(retrieved->name, "updated_trigger");
    EXPECT_EQ(retrieved->cooldown, 2000);
}

TEST_F(TriggerTest, UpdateNonExistentTrigger) {
    TriggerConfig config;
    config.name = "test";
    config.condition.type = TriggerType::TimeElapsed;
    config.condition.enabled = true;

    EXPECT_FALSE(manager->update(99999, config));
}

// ========== Trigger Configuration ==========

TEST_F(TriggerTest, GetTriggerConfig) {
    TriggerConfig config;
    config.name = "config_test";
    config.condition.type = TriggerType::ColorFound;
    config.condition.value = "0xFF0000";
    config.condition.region = {10, 20, 100, 100};
    config.condition.tolerance = 10;
    config.cooldown = 500;
    config.enabled = true;
    config.oneShot = true;

    TriggerActionData action;
    action.type = BasicTriggerAction::Log;
    action.value = "Test log message";
    config.actions.push_back(action);

    size_t id = manager->add(config);

    auto retrieved = manager->getTriggerConfig(id);
    ASSERT_TRUE(retrieved.has_value());
    EXPECT_EQ(retrieved->name, "config_test");
    EXPECT_EQ(retrieved->condition.type, TriggerType::ColorFound);
    EXPECT_EQ(retrieved->condition.value, "0xFF0000");
    EXPECT_EQ(retrieved->condition.region.x, 10);
    EXPECT_EQ(retrieved->condition.region.y, 20);
    EXPECT_EQ(retrieved->condition.region.width, 100);
    EXPECT_EQ(retrieved->condition.region.height, 100);
    EXPECT_EQ(retrieved->condition.tolerance, 10);
    EXPECT_TRUE(retrieved->oneShot);
    EXPECT_EQ(retrieved->actions.size(), 1);
    EXPECT_EQ(retrieved->actions[0].type, BasicTriggerAction::Log);
}

TEST_F(TriggerTest, GetAllTriggerConfigs) {
    manager->add([] {
        TriggerConfig c;
        c.name = "trigger1";
        c.condition.type = TriggerType::TimeElapsed;
        c.condition.interval = 100;
        c.condition.enabled = true;
        c.cooldown = 1000;
        c.enabled = true;
        return c;
    }());

    manager->add([] {
        TriggerConfig c;
        c.name = "trigger2";
        c.condition.type = TriggerType::TimeElapsed;
        c.condition.interval = 200;
        c.condition.enabled = true;
        c.cooldown = 2000;
        c.enabled = true;
        return c;
    }());

    auto configs = manager->getAllTriggerConfigs();
    EXPECT_EQ(configs.size(), 2);
}

// ========== Trigger Instances ==========

TEST_F(TriggerTest, GetAllTriggerInstances) {
    TriggerConfig config;
    config.name = "instance_test";
    config.condition.type = TriggerType::TimeElapsed;
    config.condition.interval = 100;
    config.condition.enabled = true;
    config.cooldown = 1000;
    config.enabled = true;

    size_t id = manager->add(config);

    auto instances = manager->getAllTriggerInstances();
    ASSERT_EQ(instances.size(), 1);
    EXPECT_EQ(instances[0].id, id);
    EXPECT_GT(instances[0].startTime, 0);
    EXPECT_EQ(instances[0].lastTriggerTime, 0);
    EXPECT_FALSE(instances[0].triggered);
}

// ========== Start/Stop ==========

TEST_F(TriggerTest, StartStopManager) {
    EXPECT_FALSE(manager->isRunning(1));  // No triggers yet

    TriggerConfig config;
    config.name = "start_test";
    config.condition.type = TriggerType::TimeElapsed;
    config.condition.interval = 100;
    config.condition.enabled = true;
    config.cooldown = 1000;
    config.enabled = true;

    size_t id = manager->add(config);

    manager->start();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    manager->stop();
    EXPECT_TRUE(manager->hasTrigger(id));
}

// ========== Multiple Triggers ==========

TEST_F(TriggerTest, MultipleTriggers) {
    for (int i = 0; i < 5; ++i) {
        TriggerConfig config;
        config.name = "trigger_" + std::to_string(i);
        config.condition.type = TriggerType::TimeElapsed;
        config.condition.interval = 100 * (i + 1);
        config.condition.enabled = true;
        config.cooldown = 1000;
        config.enabled = true;
        manager->add(config);
    }

    EXPECT_EQ(manager->getTriggerCount(), 5);

    auto configs = manager->getAllTriggerConfigs();
    EXPECT_EQ(configs.size(), 5);

    auto instances = manager->getAllTriggerInstances();
    EXPECT_EQ(instances.size(), 5);
}

// ========== Trigger Action Types ==========

TEST_F(TriggerTest, AllActionTypesExist) {
    // Verify all action types can be set correctly
    std::vector<BasicTriggerAction> types = {
        BasicTriggerAction::RunScript,
        BasicTriggerAction::Click,
        BasicTriggerAction::KeyPress,
        BasicTriggerAction::Type,
        BasicTriggerAction::StopScript,
        BasicTriggerAction::PauseScript,
        BasicTriggerAction::ShowMessage,
        BasicTriggerAction::PlayAudio,
        BasicTriggerAction::Log
    };

    for (auto type : types) {
        TriggerActionData action;
        action.type = type;
        action.value = "test_value";
        action.x = 100;
        action.y = 200;
        action.delay = 50;

        TriggerConfig config;
        config.name = "action_test";
        config.condition.type = TriggerType::TimeElapsed;
        config.condition.interval = 100;
        config.condition.enabled = true;
        config.actions.push_back(action);
        config.cooldown = 1000;
        config.enabled = true;

        size_t id = manager->add(config);
        EXPECT_GT(id, 0);

        auto retrieved = manager->getTriggerConfig(id);
        ASSERT_TRUE(retrieved.has_value());
        EXPECT_EQ(retrieved->actions[0].type, type);
    }
}

// ========== TriggerEngine Tests ==========

class TriggerEngineTest : public ::testing::Test {
protected:
    void SetUp() override {
        engine = std::make_unique<TriggerEngine>();
    }

    void TearDown() override {
        engine->stop();
        engine.reset();
    }

    std::unique_ptr<TriggerEngine> engine;
};

TEST_F(TriggerEngineTest, InitialState) {
    EXPECT_FALSE(engine->isRunning());
    EXPECT_NE(engine->getManager(), nullptr);

    auto stats = engine->getStats();
    EXPECT_EQ(stats.totalTriggers, 0);
}

TEST_F(TriggerEngineTest, StartStop) {
    EXPECT_TRUE(engine->start());
    EXPECT_TRUE(engine->isRunning());

    engine->stop();
    EXPECT_FALSE(engine->isRunning());
}

TEST_F(TriggerEngineTest, StartWhenAlreadyRunning) {
    engine->start();
    EXPECT_TRUE(engine->start());  // Should be idempotent
    EXPECT_TRUE(engine->isRunning());

    engine->stop();
}

TEST_F(TriggerEngineTest, GetStats) {
    TriggerConfig config;
    config.name = "stats_trigger";
    config.condition.type = TriggerType::TimeElapsed;
    config.condition.interval = 100;
    config.condition.enabled = true;
    config.cooldown = 1000;
    config.enabled = true;

    auto* mgr = engine->getManager();
    mgr->add(config);

    auto stats = engine->getStats();
    EXPECT_EQ(stats.totalTriggers, 1);
}

TEST_F(TriggerEngineTest, EnableDisableByName) {
    auto* mgr = engine->getManager();

    TriggerConfig config;
    config.name = "test_trigger";
    config.condition.type = TriggerType::TimeElapsed;
    config.condition.interval = 100;
    config.condition.enabled = true;
    config.cooldown = 1000;
    config.enabled = true;

    mgr->add(config);

    // Engine doesn't track names directly, so this tests the interface
    EXPECT_FALSE(engine->enableTrigger("non_existent"));
    EXPECT_FALSE(engine->disableTrigger("non_existent"));
}

TEST_F(TriggerEngineTest, LoadFromLuaNonexistentFile) {
    EXPECT_FALSE(engine->loadFromLua("/nonexistent/trigger_config.lua"));
}

TEST_F(TriggerEngineTest, LoadFromYAMLReturnsFalse) {
    EXPECT_FALSE(engine->loadFromYAML("/nonexistent/config.yaml"));
}

TEST_F(TriggerEngineTest, StopWhenNotRunningDoesNotCrash) {
    EXPECT_NO_THROW(engine->stop());
}

TEST_F(TriggerEngineTest, DoubleStopDoesNotCrash) {
    engine->start();
    EXPECT_NO_THROW(engine->stop());
    EXPECT_NO_THROW(engine->stop());
}

TEST_F(TriggerEngineTest, GetStatsEmpty) {
    auto stats = engine->getStats();
    EXPECT_EQ(stats.totalTriggers, 0);
    EXPECT_EQ(stats.enabledTriggers, 0);
    EXPECT_EQ(stats.totalTriggered, 0);
}

TEST_F(TriggerEngineTest, EnableDisableWithNoTriggers) {
    EXPECT_FALSE(engine->enableTrigger("any"));
    EXPECT_FALSE(engine->disableTrigger("any"));
}

// ========== Unified event source: hits/actions dispatched to wingman.event ==========
// TriggerManager synchronously emits "trigger.fired" on a hit and "trigger.action" after an action
// (source "trigger"). TimeElapsed triggers run on the watchLoop thread; assert positively that
// an event appeared without assuming exactly one occurrence.
TEST_F(TriggerTest, FireEmitsUnifiedEvent) {
    TriggerConfig config;
    config.name = "emit_test";
    config.condition.type = TriggerType::TimeElapsed;
    config.condition.interval = 30;
    config.condition.enabled = true;
    config.cooldown = 0; // No cooldown, fire as soon as possible
    config.enabled = true;
    config.oneShot = false;
    // A Log action (no input/external program dependency) can complete after a hit
    TriggerActionData logAction;
    logAction.type = BasicTriggerAction::Log;
    logAction.value = "emit_test_action";
    config.actions.push_back(logAction);

    std::mutex mutex;
    std::string lastEventName;
    int firedCount = 0;
    int actionCount = 0;
    const uint64_t subFired = EventHub::instance().subscribe("trigger.fired",
        [&](const EventMessage& msg) {
            std::lock_guard<std::mutex> lock(mutex);
            lastEventName = msg.payload.value("name", "");
            ++firedCount;
        });
    const uint64_t subAction = EventHub::instance().subscribe("trigger.action",
        [&](const EventMessage& msg) {
            std::lock_guard<std::mutex> lock(mutex);
            ++actionCount;
        });
    ASSERT_NE(subFired, 0u);
    ASSERT_NE(subAction, 0u);

    manager->add(config);
    manager->start();

    bool got = false;
    for (int waited = 0; waited < 3000 && !got; waited += 25) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            got = firedCount > 0 && actionCount > 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    manager->stop();
    EventHub::instance().unsubscribe(subFired);
    EventHub::instance().unsubscribe(subAction);

    EXPECT_TRUE(got) << "trigger.fired/action not emitted to EventHub";
    std::lock_guard<std::mutex> lock(mutex);
    EXPECT_EQ(lastEventName, "emit_test");
    EXPECT_GT(firedCount, 0);
    EXPECT_GT(actionCount, 0);
}
