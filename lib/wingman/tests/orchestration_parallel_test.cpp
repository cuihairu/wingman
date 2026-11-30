#include "orchestration_test_helpers.hpp"

TEST(OrchestrationModuleTest, IndependentWorkflowsRunConcurrently) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());

	std::atomic<bool> firstStarted{false};
	std::atomic<bool> firstRelease{false};
	auto first = ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
		firstStarted = true;
		while (!firstRelease) std::this_thread::sleep_for(std::chrono::milliseconds(5));
		return ScriptValue::null();
	}, true);
	auto second = callable([] { return ScriptValue::null(); });

	// the second workflow must not be blocked by the first's hold: each has its own scheduling thread
	auto wf1 = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({ScriptValue::fromObject({
			{"id", ScriptValue::fromString("a")},
			{"run", first}
		})})}
	})});
	auto wf2 = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({ScriptValue::fromObject({
			{"id", ScriptValue::fromString("x")},
			{"run", second}
		})})}
	})});
	ASSERT_TRUE(wf1.isString() && wf2.isString());

	auto workflow2 = get({wf2});
	ASSERT_TRUE(spinUntil([&] {
		workflow2 = get({wf2});
		const ScriptValue* status = workflow2.get("status");
		return status && status->isString() && status->asString() == "succeeded";
	}));
	ASSERT_EQ(taskStatus(workflow2, "x"), "succeeded");

	firstRelease = true;
	auto workflow1 = get({wf1});
	ASSERT_TRUE(spinUntil([&] {
		workflow1 = get({wf1});
		const ScriptValue* status = workflow1.get("status");
		return status && status->isString() && status->asString() == "succeeded";
	}));
}


// ========== concurrency control (maxParallel) ==========

TEST(OrchestrationModuleTest, MaxParallelTwoRunsIndependentTasksConcurrently) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	std::atomic<bool> aStarted{false};
	std::atomic<bool> bStarted{false};
	std::atomic<bool> aRelease{false};
	ScopedFlag releaseA{aRelease};
	auto a = ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
		aStarted = true;
		while (!aRelease) std::this_thread::sleep_for(std::chrono::milliseconds(5));
		return ScriptValue::null();
	}, true);
	auto b = ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
		bStarted = true;
		return ScriptValue::null();
	}, true);

	// maxParallel=2: while a holds, the independent task b must have started (no dependency means it can run in parallel)
	auto workflowId = submit({ScriptValue::fromObject({
		{"maxParallel", ScriptValue::fromInt(2)},
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", a}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", b}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	ASSERT_TRUE(spinUntil([&] { return aStarted.load() && bStarted.load(); }));

	aRelease = true;
	auto workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "succeeded";
	}));
	ASSERT_EQ(taskStatus(workflow, "a"), "succeeded");
	ASSERT_EQ(taskStatus(workflow, "b"), "succeeded");
}

TEST(OrchestrationModuleTest, MaxParallelCapsConcurrentTasks) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	// a and b hold the quota; c must wait for a free slot -- c not started is a
	// timing-independent invariant (the scheduler picks tasks only when
	// runningCount < maxParallel)
	std::atomic<bool> aStarted{false}, bStarted{false}, cStarted{false};
	std::atomic<bool> aRelease{false}, bRelease{false};
	ScopedFlag releaseA{aRelease}, releaseB{bRelease};
	auto blocked = [](std::atomic<bool>& started, std::atomic<bool>& release) {
		return ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
			started = true;
			while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(5));
			return ScriptValue::null();
		}, true);
	};
	auto c = ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
		cStarted = true;
		return ScriptValue::null();
	}, true);

	auto workflowId = submit({ScriptValue::fromObject({
		{"maxParallel", ScriptValue::fromInt(2)},
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({{"id", ScriptValue::fromString("a")}, {"run", blocked(aStarted, aRelease)}}),
			ScriptValue::fromObject({{"id", ScriptValue::fromString("b")}, {"run", blocked(bStarted, bRelease)}}),
			ScriptValue::fromObject({{"id", ScriptValue::fromString("c")}, {"run", c}})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	ASSERT_TRUE(spinUntil([&] { return aStarted.load() && bStarted.load(); }));
	// quota is full: even with ample scheduling opportunities, c must not start
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	EXPECT_FALSE(cStarted.load());

	// release one task to open a slot -> c starts
	aRelease = true;
	ASSERT_TRUE(spinUntil([&] { return cStarted.load(); }));
	bRelease = true;

	auto workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "succeeded";
	}));
}

TEST(OrchestrationModuleTest, MaxParallelDefaultKeepsSerialExecution) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	// without maxParallel (default 1): the independent task b must not start while
	// a holds -- the v1 serial semantics are preserved
	std::atomic<bool> aStarted{false}, bStarted{false};
	std::atomic<bool> aRelease{false};
	ScopedFlag releaseA{aRelease};
	auto a = ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
		aStarted = true;
		while (!aRelease) std::this_thread::sleep_for(std::chrono::milliseconds(5));
		return ScriptValue::null();
	}, true);
	auto b = ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
		bStarted = true;
		return ScriptValue::null();
	}, true);

	auto workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({{"id", ScriptValue::fromString("a")}, {"run", a}}),
			ScriptValue::fromObject({{"id", ScriptValue::fromString("b")}, {"run", b}})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	ASSERT_TRUE(spinUntil([&] { return aStarted.load(); }));
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	EXPECT_FALSE(bStarted.load());

	aRelease = true;
	auto workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "succeeded";
	}));
	ASSERT_EQ(taskStatus(workflow, "b"), "succeeded");
}

TEST(OrchestrationModuleTest, SubmitRejectsInvalidMaxParallel) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	ASSERT_FALSE(submit.name.empty());

	std::atomic<int> errorEvents{0};
	auto sub = wingman::EventHub::instance().subscribe("orchestration.error",
		[&](const wingman::EventMessage&) { errorEvents++; },
		"orchestration-test");

	auto goodRun = callable([] { return ScriptValue::null(); });
	auto makeWf = [&](const ScriptValue& mp) {
		return ScriptValue::fromObject({
			{"maxParallel", mp},
			{"tasks", ScriptValue::fromArray({ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", goodRun}
			})})}
		});
	};
	// 0 and negatives rejected (non-integer types become 0 via asInt, same rejection path)
	ASSERT_TRUE(submit({makeWf(ScriptValue::fromInt(0))}).isNull());
	ASSERT_TRUE(submit({makeWf(ScriptValue::fromInt(-1))}).isNull());
	ASSERT_EQ(errorEvents.load(), 2);

	// explicit maxParallel=1 is legal and schedules as usual
	auto id = submit({makeWf(ScriptValue::fromInt(1))});
	ASSERT_TRUE(id.isString());

	wingman::EventHub::instance().unsubscribe(sub);
}

TEST(OrchestrationModuleTest, ParallelExecutionRespectsDependencies) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	// diamond dependency graph with maxParallel=2: concurrency applies only to
	// tasks without dependency relations, dependency-edge constraints are
	// unchanged (b/c must both start after a and before d)
	EventLog log;
	auto recorded = [&](const std::string& event) {
		return ScriptValue::fromCallable([&log, event](const std::vector<ScriptValue>&) -> ScriptValue {
			log.push(event);
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
			return ScriptValue::null();
		}, true);
	};

	auto workflowId = submit({ScriptValue::fromObject({
		{"maxParallel", ScriptValue::fromInt(2)},
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({{"id", ScriptValue::fromString("a")}, {"run", recorded("a")}}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", recorded("b")},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("c")},
				{"run", recorded("c")},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("d")},
				{"run", recorded("d")},
				{"dependsOn", ScriptValue::fromArray({
					ScriptValue::fromString("b"),
					ScriptValue::fromString("c")
				})}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	auto workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "succeeded";
	}));

	// dependency-order invariants: a finishes before b/c start, and both b and c finish before d starts
	EXPECT_LT(log.index("a"), log.index("b"));
	EXPECT_LT(log.index("a"), log.index("c"));
	EXPECT_LT(log.index("b"), log.index("d"));
	EXPECT_LT(log.index("c"), log.index("d"));
}

TEST(OrchestrationModuleTest, CancelWorkflowWithParallelTasksRunning) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto cancel = findFn(mod, "cancel_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(cancel.name.empty());
	ASSERT_FALSE(get.name.empty());

	// with two tasks executing concurrently, cancellation cooperatively cancels
	// both and the scheduling thread finalizes as canceled
	std::atomic<bool> aRelease{false}, bRelease{false};
	ScopedFlag releaseA{aRelease}, releaseB{bRelease};
	auto blocked = [](std::atomic<bool>& release) {
		return ScriptValue::fromCallable([&release](const std::vector<ScriptValue>&) -> ScriptValue {
			while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(5));
			return ScriptValue::null();
		}, true);
	};
	auto workflowId = submit({ScriptValue::fromObject({
		{"maxParallel", ScriptValue::fromInt(2)},
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({{"id", ScriptValue::fromString("a")}, {"run", blocked(aRelease)}}),
			ScriptValue::fromObject({{"id", ScriptValue::fromString("b")}, {"run", blocked(bRelease)}})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	auto cancelRes = cancel({workflowId});
	ASSERT_TRUE(cancelRes.isBool());
	ASSERT_TRUE(cancelRes.asBool());

	auto workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "canceled";
	}));
	ASSERT_EQ(taskStatus(workflow, "a"), "canceled");
	ASSERT_EQ(taskStatus(workflow, "b"), "canceled");

	// release the held workers (cooperative cancel does not interrupt the callable
	// body, so the test must keep the work body finite)
	aRelease = true;
	bRelease = true;
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "canceled";
	}));
}

