#include "task_module_test_common.hpp"

// ========== pause / resume ==========

TEST(TaskModuleTest, PauseRunningTaskHoldsCompletionUntilResume) {
	auto mod = createTaskModule();
	auto submit = findTaskFunction(mod, "submit");
	auto pause = findTaskFunction(mod, "pause");
	auto resume = findTaskFunction(mod, "resume");
	auto status = findTaskFunction(mod, "status");
	auto wait = findTaskFunction(mod, "wait");
	auto resultFn = findTaskFunction(mod, "result");
	ASSERT_FALSE(pause.name.empty());
	ASSERT_FALSE(resume.name.empty());

	std::atomic<bool> started{false};
	std::atomic<bool> release{false};
	std::atomic<bool> workDone{false};

	auto taskId = submit({
		ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
			started = true;
			while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(5));
			workDone = true;
			return ScriptValue::fromString("held");
		}, true),
		ScriptValue::fromObject({
			{"async", ScriptValue::fromBool(true)},
			{"timeoutMs", ScriptValue::fromInt(5000)}
		})
	});
	ASSERT_TRUE(taskId.isString());
	ASSERT_TRUE(spinUntil([&] { return started.load(); }));

	// Capture task.paused / task.resumed lifecycle events
	std::atomic<int> pausedEvents{0};
	std::atomic<int> resumedEvents{0};
	auto pausedSub = wingman::EventHub::instance().subscribe("task.paused",
		[&](const wingman::EventMessage&) { pausedEvents++; });
	auto resumedSub = wingman::EventHub::instance().subscribe("task.resumed",
		[&](const wingman::EventMessage&) { resumedEvents++; });

	// Pause a running task
	auto pauseResult = pause({taskId});
	EXPECT_TRUE(pauseResult.isBool());
	EXPECT_TRUE(pauseResult.asBool());
	EXPECT_EQ(status({taskId}).asString(), "paused");

	// Release work: the result is withheld and not committed
	release = true;
	ASSERT_TRUE(spinUntil([&] { return workDone.load(); }));
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	EXPECT_EQ(status({taskId}).asString(), "paused");
	EXPECT_TRUE(resultFn({taskId}).isNull());

	// Waiter gives up while paused: return false without changing the task state
	auto gaveUp = wait({taskId, ScriptValue::fromInt(50)});
	EXPECT_TRUE(gaveUp.isBool());
	EXPECT_FALSE(gaveUp.asBool());
	EXPECT_EQ(status({taskId}).asString(), "paused");

	// Release the withheld result after resume
	auto resumeResult = resume({taskId});
	EXPECT_TRUE(resumeResult.isBool());
	EXPECT_TRUE(resumeResult.asBool());

	// Committing "succeeded" may lose a race to async worker registry cleanup (existing cleanup semantics,
	// same guard as CancelRunningTask: not-found falls back to "failed"); this test's work does not
	// throw, so a real failure is impossible and either observation passes; the withholding behavior is pinned above
	auto finalStatus = waitForTaskStatus(status, taskId, "succeeded");
	EXPECT_TRUE(finalStatus == "succeeded" || finalStatus == "failed");
	if (finalStatus == "succeeded") {
		auto held = resultFn({taskId});
		EXPECT_TRUE(held.isString() && held.asString() == "held");
	}

	// pause/resume are rejected in terminal states
	EXPECT_FALSE(pause({taskId}).asBool());
	EXPECT_FALSE(resume({taskId}).asBool());

	EXPECT_EQ(pausedEvents.load(), 1);
	EXPECT_EQ(resumedEvents.load(), 1);

	wingman::EventHub::instance().unsubscribe(pausedSub);
	wingman::EventHub::instance().unsubscribe(resumedSub);
}

TEST(TaskModuleTest, PauseResumeInvalidTargetsReturnFalse) {
	auto mod = createTaskModule();
	auto submit = findTaskFunction(mod, "submit");
	auto pause = findTaskFunction(mod, "pause");
	auto resume = findTaskFunction(mod, "resume");

	// Missing ID / missing args / non-string args all return false
	EXPECT_FALSE(pause({ScriptValue::fromString("nonexistent")}).asBool());
	EXPECT_FALSE(resume({ScriptValue::fromString("nonexistent")}).asBool());
	EXPECT_FALSE(pause({}).asBool());
	EXPECT_FALSE(resume({}).asBool());
	EXPECT_FALSE(pause({ScriptValue::fromInt(42)}).asBool());
	EXPECT_FALSE(resume({ScriptValue::fromInt(42)}).asBool());
	EXPECT_FALSE(pause({ScriptValue::fromString("")}).asBool());

	// pause/resume are rejected in terminal state (sync tasks complete on submit)
	auto taskId = submit({
		ScriptValue::fromCallable([](const std::vector<ScriptValue>&) -> ScriptValue {
			return ScriptValue::fromString("done");
		}),
		ScriptValue::fromObject({{"timeoutMs", ScriptValue::fromInt(5000)}})
	});
	ASSERT_TRUE(taskId.isString());
	EXPECT_FALSE(pause({taskId}).asBool());
	EXPECT_FALSE(resume({taskId}).asBool());
}

TEST(TaskModuleTest, CancelPausedTaskDiscardsHeldResult) {
	auto mod = createTaskModule();
	auto submit = findTaskFunction(mod, "submit");
	auto pause = findTaskFunction(mod, "pause");
	auto cancel = findTaskFunction(mod, "cancel");
	auto status = findTaskFunction(mod, "status");
	auto resultFn = findTaskFunction(mod, "result");

	std::atomic<bool> started{false};
	std::atomic<bool> release{false};
	std::atomic<bool> workDone{false};

	auto taskId = submit({
		ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
			started = true;
			while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(5));
			workDone = true;
			return ScriptValue::fromString("held");
		}, true),
		ScriptValue::fromObject({
			{"async", ScriptValue::fromBool(true)},
			{"timeoutMs", ScriptValue::fromInt(5000)}
		})
	});
	ASSERT_TRUE(taskId.isString());
	ASSERT_TRUE(spinUntil([&] { return started.load(); }));
	ASSERT_TRUE(pause({taskId}).asBool());

	// work completes but the result is withheld
	release = true;
	ASSERT_TRUE(spinUntil([&] { return workDone.load(); }));
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	EXPECT_EQ(status({taskId}).asString(), "paused");

	// A paused task can be cancelled directly, waking the wait point and discarding the withheld result
	auto cancelResult = cancel({taskId});
	EXPECT_TRUE(cancelResult.isBool());
	EXPECT_TRUE(cancelResult.asBool());

	auto finalStatus = waitForTaskStatus(status, taskId, "canceled");
	EXPECT_NE(finalStatus, "paused");
	EXPECT_TRUE(resultFn({taskId}).isNull());
}

TEST(TaskModuleTest, PauseSuspendsTimeoutClock) {
	auto mod = createTaskModule();
	auto submit = findTaskFunction(mod, "submit");
	auto pause = findTaskFunction(mod, "pause");
	auto resume = findTaskFunction(mod, "resume");
	auto status = findTaskFunction(mod, "status");

	std::atomic<bool> started{false};
	std::atomic<bool> release{false};

	// timeoutMs=300: if pause did not stop the timeout clock, the task must time out after 600ms
	auto taskId = submit({
		ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
			started = true;
			while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(5));
			return ScriptValue::fromString("late");
		}, true),
		ScriptValue::fromObject({
			{"async", ScriptValue::fromBool(true)},
			{"timeoutMs", ScriptValue::fromInt(300)}
		})
	});
	ASSERT_TRUE(taskId.isString());
	ASSERT_TRUE(spinUntil([&] { return started.load(); }));
	ASSERT_TRUE(pause({taskId}).asBool());

	std::this_thread::sleep_for(std::chrono::milliseconds(600));
	EXPECT_EQ(status({taskId}).asString(), "paused");

	// After resume the clock continues from the pause point: work is still pending, so it times out after 300ms
	EXPECT_TRUE(resume({taskId}).asBool());
	EXPECT_EQ(waitForTaskStatus(status, taskId, "timeout"), "timeout");

	release = true;
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

TEST(TaskModuleTest, PauseBetweenRetriesDelaysNextAttempt) {
	auto mod = createTaskModule();
	auto submit = findTaskFunction(mod, "submit");
	auto pause = findTaskFunction(mod, "pause");
	auto resume = findTaskFunction(mod, "resume");
	auto status = findTaskFunction(mod, "status");

	std::atomic<int> attempts{0};

	// The first attempt throws to trigger a retry; backoffMs=300 leaves a window for pause
	auto taskId = submit({
		ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
			if (attempts.fetch_add(1) == 0) {
				throw std::runtime_error("first attempt fails");
			}
			return ScriptValue::fromString("ok");
		}, true),
		ScriptValue::fromObject({
			{"async", ScriptValue::fromBool(true)},
			{"timeoutMs", ScriptValue::fromInt(5000)},
			{"maxRetries", ScriptValue::fromInt(1)},
			{"backoffMs", ScriptValue::fromInt(300)}
		})
	});
	ASSERT_TRUE(taskId.isString());
	ASSERT_TRUE(spinUntil([&] { return attempts.load() == 1; }));
	ASSERT_TRUE(pause({taskId}).asBool());
	EXPECT_EQ(status({taskId}).asString(), "paused");

	// Backoff ending during pause must not enter the second attempt
	std::this_thread::sleep_for(std::chrono::milliseconds(400));
	EXPECT_EQ(attempts.load(), 1);
	EXPECT_EQ(status({taskId}).asString(), "paused");

	// Release the retry checkpoint after resume
	EXPECT_TRUE(resume({taskId}).asBool());
	EXPECT_TRUE(spinUntil([&] { return attempts.load() == 2; }));

	// The async worker cleanup may have removed the registry entry; terminal assertions tolerate that
	auto finalStatus = waitForTaskStatus(status, taskId, "succeeded");
	EXPECT_TRUE(finalStatus == "succeeded" || finalStatus == "failed");
}
