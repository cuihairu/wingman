#include "orchestration_test_helpers.hpp"

// ========== dependency graph scheduling ==========

TEST(OrchestrationModuleTest, LinearChainRunsInDependencyOrder) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	EventLog log;
	auto work = [&](const std::string& name) {
		return callable([&log, name]() -> ScriptValue {
			log.push(name + "-start");
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
			log.push(name + "-end");
			return ScriptValue::null();
		});
	};

	auto workflowId = submit({ScriptValue::fromObject({
		{"name", ScriptValue::fromString("chain")},
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", work("a")},
				{"dependsOn", ScriptValue::fromArray({})}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", work("b")},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("c")},
				{"run", work("c")},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("b")})}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	// poll until the workflow reaches a terminal state
	auto workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() &&
			(status->asString() == "succeeded" || status->asString() == "failed");
	}));
	ASSERT_EQ(workflow.get("status")->asString(), "succeeded");
	ASSERT_EQ(taskStatus(workflow, "a"), "succeeded");
	ASSERT_EQ(taskStatus(workflow, "b"), "succeeded");
	ASSERT_EQ(taskStatus(workflow, "c"), "succeeded");

	// the event sequence pins the dependency order: b starts only after a fully ends, c starts only after b ends
	const auto events = log.snapshot();
	ASSERT_EQ(events.size(), 6u);
	ASSERT_EQ(log.index("a-end"), 1u);
	ASSERT_LT(log.index("a-end"), log.index("b-start"));
	ASSERT_LT(log.index("b-end"), log.index("c-start"));
}

TEST(OrchestrationModuleTest, DiamondFanOutFanInRespectsDependencies) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	EventLog log;
	auto work = [&](const std::string& name) {
		return callable([&log, name]() -> ScriptValue {
			log.push(name + "-start");
			log.push(name + "-end");
			return ScriptValue::null();
		});
	};

	auto workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", work("a")}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", work("b")},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("c")},
				{"run", work("c")},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("d")},
				{"run", work("d")},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("b"), ScriptValue::fromString("c")})}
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
	ASSERT_EQ(workflow.get("status")->asString(), "succeeded");

	// a precedes b/c; d runs only after both b and c have ended
	const auto events = log.snapshot();
	ASSERT_EQ(log.index("a-end"), 1u);
	ASSERT_LT(log.index("a-end"), log.index("b-start"));
	ASSERT_LT(log.index("a-end"), log.index("c-start"));
	ASSERT_LT(log.index("b-end"), log.index("d-start"));
	ASSERT_LT(log.index("c-end"), log.index("d-start"));
}

TEST(OrchestrationModuleTest, BlockedStatusObservableWhileDependencyRunning) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	std::atomic<bool> aStarted{false};
	std::atomic<bool> aRelease{false};
	auto a = ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
		aStarted = true;
		while (!aRelease) std::this_thread::sleep_for(std::chrono::milliseconds(5));
		return ScriptValue::null();
	}, true);
	auto b = callable([] { return ScriptValue::null(); });

	auto workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", a}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", b},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	// dependency blocking is observable: a running, b blocked, workflow running
	ASSERT_TRUE(spinUntil([&] { return aStarted.load(); }));
	auto workflow = get({workflowId});
	ASSERT_EQ(workflow.get("status")->asString(), "running");
	ASSERT_EQ(taskStatus(workflow, "a"), "running");
	ASSERT_EQ(taskStatus(workflow, "b"), "blocked");

	// after releasing a, the whole chain succeeds
	aRelease = true;
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "succeeded";
	}));
	ASSERT_EQ(taskStatus(workflow, "b"), "succeeded");
}

// ========== propagation matrix (predecessor failure/cancel/timeout -> dependent skip) ==========

TEST(OrchestrationModuleTest, FailedPredecessorSkipsDependents) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	std::atomic<int> bAttempts{0};
	auto a = callable([]() -> ScriptValue {
		throw std::runtime_error("boom");
	});
	auto b = ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
		bAttempts++;
		return ScriptValue::null();
	}, true);

	auto workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", a}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", b},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	auto workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() &&
			(status->asString() == "failed" || status->asString() == "succeeded");
	}));
	ASSERT_EQ(workflow.get("status")->asString(), "failed");
	ASSERT_EQ(taskStatus(workflow, "a"), "failed");
	ASSERT_EQ(taskStatus(workflow, "b"), "skipped");
	// a skipped task must not start
	ASSERT_EQ(bAttempts.load(), 0);
	// the failed task carries an error message (task module semantics)
	const ScriptValue* aErr = nullptr;
	const ScriptValue* tasks = workflow.get("tasks");
	ASSERT_TRUE(tasks && tasks->isArray());
	for (size_t i = 0; i < tasks->size(); ++i) {
		const ScriptValue& t = tasks->at(i);
		const ScriptValue* id = t.get("id");
		if (id && id->isString() && id->asString() == "a") {
			aErr = t.get("error");
		}
	}
	ASSERT_TRUE(aErr != nullptr && aErr->isString());
	ASSERT_EQ(aErr->asString(), "boom");
}

TEST(OrchestrationModuleTest, IndependentBranchRunsWhenSiblingFails) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	std::atomic<int> cAttempts{0};
	auto a = callable([]() -> ScriptValue {
		throw std::runtime_error("boom");
	});
	auto c = ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
		cAttempts++;
		return ScriptValue::null();
	}, true);

	// a fails; c, which has no dependency on a, must still run -- failure propagates only along dependency edges
	auto workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", a}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("c")},
				{"run", c}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	auto workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "failed";
	}));
	ASSERT_EQ(workflow.get("status")->asString(), "failed");
	ASSERT_EQ(taskStatus(workflow, "a"), "failed");
	ASSERT_EQ(taskStatus(workflow, "c"), "succeeded");
	ASSERT_EQ(cAttempts.load(), 1);
}

TEST(OrchestrationModuleTest, SkipPropagatesTransitively) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	auto a = callable([]() -> ScriptValue {
		throw std::runtime_error("boom");
	});
	auto run = callable([] { return ScriptValue::null(); });

	// a fails -> b skips -> c (depends on b) skips in a chain
	auto workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", a}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", run},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("c")},
				{"run", run},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("b")})}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	auto workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "failed";
	}));
	ASSERT_EQ(taskStatus(workflow, "a"), "failed");
	ASSERT_EQ(taskStatus(workflow, "b"), "skipped");
	ASSERT_EQ(taskStatus(workflow, "c"), "skipped");
}

TEST(OrchestrationModuleTest, TimeoutPredecessorSkipsDependents) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	auto a = ScriptValue::fromCallable([](const std::vector<ScriptValue>&) -> ScriptValue {
		std::this_thread::sleep_for(std::chrono::milliseconds(400));
		return ScriptValue::null();
	}, true);
	auto run = callable([] { return ScriptValue::null(); });

	// a times out (80ms < 400ms) -> downstream b skips; status follows the task module's timeout semantics
	auto workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", a},
				{"timeoutMs", ScriptValue::fromInt(80)}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", run},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	auto workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() &&
			(status->asString() == "failed" || status->asString() == "succeeded");
	}));
	ASSERT_EQ(workflow.get("status")->asString(), "failed");
	ASSERT_EQ(taskStatus(workflow, "a"), "timeout");
	ASSERT_EQ(taskStatus(workflow, "b"), "skipped");
}

TEST(OrchestrationModuleTest, RetryWithinBudgetRecoversBeforePropagation) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	std::atomic<int> attempts{0};
	auto a = ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
		if (attempts.fetch_add(1) == 0) {
			throw std::runtime_error("transient");
		}
		return ScriptValue::null();
	}, true);
	auto b = callable([] { return ScriptValue::null(); });

	// failure semantics follow the task module: a failure within the retry budget
	// does not propagate, and downstream tasks are scheduled normally after recovery
	auto workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", a},
				{"maxRetries", ScriptValue::fromInt(1)},
				{"backoffMs", ScriptValue::fromInt(1)}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", b},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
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
	ASSERT_EQ(attempts.load(), 2);
	ASSERT_EQ(taskStatus(workflow, "a"), "succeeded");
	ASSERT_EQ(taskStatus(workflow, "b"), "succeeded");
}

// ========== cancellation ==========

TEST(OrchestrationModuleTest, CancelWorkflowCancelsDependents) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto cancel = findFn(mod, "cancel_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(cancel.name.empty());
	ASSERT_FALSE(get.name.empty());

	std::atomic<bool> aStarted{false};
	// cooperative cancellation cannot interrupt a running callable: work stays
	// resident for a fixed 300ms and returns naturally; cancel marks the task
	// canceled and finalizes the workflow (does not rely on work observing cancellation)
	auto a = ScriptValue::fromCallable([&](const std::vector<ScriptValue>&) -> ScriptValue {
		aStarted = true;
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		return ScriptValue::null();
	}, true);
	auto b = callable([] { return ScriptValue::null(); });

	auto workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", a}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", b},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	// cancel while running: returns true, then the whole chain is canceled
	ASSERT_TRUE(spinUntil([&] { return aStarted.load(); }));
	ASSERT_TRUE(cancel({workflowId}).asBool());

	auto workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "canceled";
	}));
	ASSERT_EQ(workflow.get("status")->asString(), "canceled");
	ASSERT_EQ(taskStatus(workflow, "a"), "canceled");
	// downstream tasks that never started are canceled (user-cancellation
	// semantics), not skipped as with a dependency failure
	ASSERT_EQ(taskStatus(workflow, "b"), "canceled");
}

TEST(OrchestrationModuleTest, CancelUnknownOrTerminalWorkflowReturnsFalse) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto cancel = findFn(mod, "cancel_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(cancel.name.empty());

	// unknown ID
	ASSERT_FALSE(cancel({ScriptValue::fromString("no-such-workflow")}).asBool());
	ASSERT_FALSE(cancel({ScriptValue::fromInt(42)}).asBool());
	ASSERT_FALSE(cancel({}).asBool());

	// a workflow already in a terminal state: always false
	auto workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({ScriptValue::fromObject({
			{"id", ScriptValue::fromString("a")},
			{"run", callable([] { return ScriptValue::null(); })}
		})})}
	})});
	ASSERT_TRUE(workflowId.isString());
	auto workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "succeeded";
	}));
	ASSERT_FALSE(cancel({workflowId}).asBool());
	// a rejected cancel must not overwrite a completed workflow
	ASSERT_EQ(get({workflowId}).get("status")->asString(), "succeeded");
}

