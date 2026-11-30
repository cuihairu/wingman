#include "orchestration_test_helpers.hpp"

// ========== query surface ==========

TEST(OrchestrationModuleTest, SnapshotShapeAndQueries) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	auto getAll = findFn(mod, "get_all_workflows");
	ASSERT_FALSE(submit.name.empty());

	auto workflowId = submit({ScriptValue::fromObject({
		{"name", ScriptValue::fromString("demo")},
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", callable([] { return ScriptValue::null(); })}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", callable([] { return ScriptValue::null(); })},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	// get_workflow with an unknown ID -> null
	ASSERT_TRUE(get({ScriptValue::fromString("no-such")}).isNull());

	// poll to a terminal state before asserting task statuses (the scheduling
	// thread may not have recorded anything yet when submit returns)
	auto workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "succeeded";
	}));
	ASSERT_TRUE(workflow.isObject());
	ASSERT_EQ(workflow.get("id")->asString(), workflowId.asString());
	ASSERT_EQ(workflow.get("name")->asString(), "demo");
	ASSERT_EQ(workflow.get("status")->asString(), "succeeded");

	const ScriptValue* tasks = workflow.get("tasks");
	ASSERT_TRUE(tasks && tasks->isArray());
	ASSERT_EQ(tasks->size(), 2u);
	const ScriptValue& first = tasks->at(0);
	ASSERT_EQ(first.get("id")->asString(), "a");
	ASSERT_EQ(first.get("status")->asString(), "succeeded");
	// a task with no dependencies has an empty dependsOn array
	const ScriptValue* firstDeps = first.get("dependsOn");
	ASSERT_TRUE(firstDeps && firstDeps->isArray() && firstDeps->size() == 0u);
	const ScriptValue& second = tasks->at(1);
	ASSERT_EQ(second.get("id")->asString(), "b");
	ASSERT_EQ(second.get("status")->asString(), "succeeded");
	const ScriptValue* secondDeps = second.get("dependsOn");
	ASSERT_TRUE(secondDeps && secondDeps->isArray());
	ASSERT_EQ(secondDeps->size(), 1u);
	ASSERT_EQ(secondDeps->at(0).asString(), "a");

	// get_all_workflows includes this workflow's snapshot
	auto all = getAll({});
	ASSERT_TRUE(all.isArray());
	bool found = false;
	for (size_t i = 0; i < all.size(); ++i) {
		const ScriptValue* id = all.at(i).get("id");
		if (id && id->isString() && id->asString() == workflowId.asString()) {
			found = true;
		}
	}
	ASSERT_TRUE(found);
}


// ========== flow-level status events ==========

// success chain: started -> task_finished x N (in scheduling order) -> finished(succeeded);
// the full order is assertable
TEST(OrchestrationModuleTest, FlowEventsOrderedForSucceededChain) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	EventLog log;
	std::mutex captureMutex;
	nlohmann::json startedPayload, finishedPayload;
	std::vector<std::pair<std::string, std::string>> finishedTasks;  // (task, status)
	auto sub = wingman::EventHub::instance().subscribe("orchestration.started",
		[&](const wingman::EventMessage& msg) {
			log.push("started");
			std::lock_guard<std::mutex> lock(captureMutex);
			startedPayload = msg.payload;
		}, "orchestration-test");
	auto subTask = wingman::EventHub::instance().subscribe("orchestration.task_finished",
		[&](const wingman::EventMessage& msg) {
			std::lock_guard<std::mutex> lock(captureMutex);
			log.push("task:" + msg.payload.value("task", ""));
			finishedTasks.emplace_back(msg.payload.value("task", ""), msg.payload.value("status", ""));
		}, "orchestration-test");
	auto subFin = wingman::EventHub::instance().subscribe("orchestration.finished",
		[&](const wingman::EventMessage& msg) {
			log.push("finished");
			std::lock_guard<std::mutex> lock(captureMutex);
			finishedPayload = msg.payload;
		}, "orchestration-test");

	auto work = callable([]() -> ScriptValue {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		return ScriptValue::null();
	});
	auto workflowId = submit({ScriptValue::fromObject({
		{"name", ScriptValue::fromString("flow-ok")},
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", work},
				{"dependsOn", ScriptValue::fromArray({})}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", work},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());
	const std::string wfId = workflowId.asString();

	ASSERT_TRUE(spinUntil([&] {
		auto workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "succeeded";
	}));
	// the finished event is emitted by the scheduling thread; wait a beat for the event to land after the snapshot reaches a terminal state
	ASSERT_TRUE(spinUntil([&] {
		std::lock_guard<std::mutex> lock(captureMutex);
		return !finishedPayload.empty();
	}));

	{
		std::lock_guard<std::mutex> lock(captureMutex);
		// full order: started -> task:a -> task:b -> finished (maxParallel defaults to serial)
		EXPECT_EQ(log.count("started"), 1u);
		EXPECT_EQ(log.count("finished"), 1u);
		EXPECT_EQ(log.index("started"), 0u);
		EXPECT_EQ(log.index("task:a"), 1u);
		EXPECT_EQ(log.index("task:b"), 2u);
		EXPECT_EQ(log.index("finished"), 3u);
		// started payload: workflow id + name
		EXPECT_EQ(startedPayload.value("workflow", ""), wfId);
		EXPECT_EQ(startedPayload.value("name", ""), "flow-ok");
		// task_finished payload: succeeded in scheduling order, with workflow ownership
		ASSERT_EQ(finishedTasks.size(), 2u);
		EXPECT_EQ(finishedTasks[0].first, "a");
		EXPECT_EQ(finishedTasks[0].second, "succeeded");
		EXPECT_EQ(finishedTasks[1].first, "b");
		EXPECT_EQ(finishedTasks[1].second, "succeeded");
		// finished payload: terminal status + counts
		EXPECT_EQ(finishedPayload.value("workflow", ""), wfId);
		EXPECT_EQ(finishedPayload.value("status", ""), "succeeded");
		const nlohmann::json& counts = finishedPayload.at("tasks");
		EXPECT_EQ(counts.value("succeeded", 0), 2);
		EXPECT_EQ(counts.value("failed", 0), 0);
		EXPECT_EQ(counts.value("skipped", 0), 0);
		EXPECT_EQ(counts.value("total", 0), 2);
	}

	wingman::EventHub::instance().unsubscribe(sub);
	wingman::EventHub::instance().unsubscribe(subTask);
	wingman::EventHub::instance().unsubscribe(subFin);
}

// failure chain: the failed task's task_finished(failed) carries an error;
// finished lands as failed; propagated skips emit no individual task events
// and are visible only in the finished counts
TEST(OrchestrationModuleTest, FlowEventsFailureChainCountsSkipped) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	EventLog log;
	std::mutex captureMutex;
	nlohmann::json finishedPayload;
	std::string failingTaskError;
	auto subTask = wingman::EventHub::instance().subscribe("orchestration.task_finished",
		[&](const wingman::EventMessage& msg) {
			log.push("task:" + msg.payload.value("task", ""));
			std::lock_guard<std::mutex> lock(captureMutex);
			if (msg.payload.value("task", "") == "a") {
				failingTaskError = msg.payload.value("error", "");
			}
		}, "orchestration-test");
	auto subFin = wingman::EventHub::instance().subscribe("orchestration.finished",
		[&](const wingman::EventMessage& msg) {
			log.push("finished");
			std::lock_guard<std::mutex> lock(captureMutex);
			finishedPayload = msg.payload;
		}, "orchestration-test");

	auto boom = callable([]() -> ScriptValue { throw std::runtime_error("boom"); });
	auto workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", boom},
				{"dependsOn", ScriptValue::fromArray({})}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", callable([]() -> ScriptValue { return ScriptValue::null(); })},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	ASSERT_TRUE(spinUntil([&] {
		auto workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "failed";
	}));
	ASSERT_TRUE(spinUntil([&] {
		std::lock_guard<std::mutex> lock(captureMutex);
		return !finishedPayload.empty();
	}));

	{
		std::lock_guard<std::mutex> lock(captureMutex);
		// only actually executed tasks emit individual events; b, skipped by propagation, does not
		EXPECT_EQ(log.count("task:a"), 1u);
		EXPECT_EQ(log.count("task:b"), 0u);
		EXPECT_EQ(failingTaskError, "boom");
		EXPECT_EQ(finishedPayload.value("status", ""), "failed");
		const nlohmann::json& counts = finishedPayload.at("tasks");
		EXPECT_EQ(counts.value("succeeded", 0), 0);
		EXPECT_EQ(counts.value("failed", 0), 1);
		EXPECT_EQ(counts.value("skipped", 0), 1);
		EXPECT_EQ(counts.value("total", 0), 2);
	}

	wingman::EventHub::instance().unsubscribe(subTask);
	wingman::EventHub::instance().unsubscribe(subFin);
}

// condition-filter chain: branches with when=false land skipped, and the workflow still succeeds (normal control flow)
TEST(OrchestrationModuleTest, FlowEventsConditionSkipKeepsSucceeded) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	std::mutex captureMutex;
	nlohmann::json finishedPayload;
	auto subFin = wingman::EventHub::instance().subscribe("orchestration.finished",
		[&](const wingman::EventMessage& msg) {
			std::lock_guard<std::mutex> lock(captureMutex);
			finishedPayload = msg.payload;
		}, "orchestration-test");

	auto workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", callable([]() -> ScriptValue { return ScriptValue::null(); })},
				{"when", callable([]() -> ScriptValue { return ScriptValue::fromBool(false); })}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", callable([]() -> ScriptValue { return ScriptValue::fromBool(true); })}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	ASSERT_TRUE(spinUntil([&] {
		auto workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "succeeded";
	}));
	ASSERT_TRUE(spinUntil([&] {
		std::lock_guard<std::mutex> lock(captureMutex);
		return !finishedPayload.empty();
	}));

	{
		std::lock_guard<std::mutex> lock(captureMutex);
		EXPECT_EQ(finishedPayload.value("status", ""), "succeeded");
		const nlohmann::json& counts = finishedPayload.at("tasks");
		EXPECT_EQ(counts.value("succeeded", 0), 1);
		EXPECT_EQ(counts.value("skipped", 0), 1);
	}

	wingman::EventHub::instance().unsubscribe(subFin);
}

// cancellation: finished(canceled) is emitted at the cancel decision point;
// tasks still running at that point emit no task_finished (the kernel's
// terminal status follows the snapshot), and are counted as other
TEST(OrchestrationModuleTest, FlowEventsCanceledReportsRunningAsOther) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto cancel = findFn(mod, "cancel_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(cancel.name.empty());
	ASSERT_FALSE(get.name.empty());

	std::mutex captureMutex;
	nlohmann::json finishedPayload;
	size_t taskEvents = 0;
	auto subTask = wingman::EventHub::instance().subscribe("orchestration.task_finished",
		[&](const wingman::EventMessage&) {
			std::lock_guard<std::mutex> lock(captureMutex);
			++taskEvents;
		}, "orchestration-test");
	auto subFin = wingman::EventHub::instance().subscribe("orchestration.finished",
		[&](const wingman::EventMessage& msg) {
			std::lock_guard<std::mutex> lock(captureMutex);
			finishedPayload = msg.payload;
		}, "orchestration-test");

	// The flag is held via shared_ptr by both the worker and the test: the
	// worker's lifetime is not tied to the test frame (workflows are registered
	// in a process-level manager and joined only at exit) -- a stack flag would
	// dangle once the test frame ended; if the worker's 5ms poll missed the
	// true in that frame's memory, later reads would see garbage from a reused
	// stack frame and loop forever, hanging the exit join
	auto release = std::make_shared<std::atomic<bool>>(false);
	auto blocked = ScriptValue::fromCallable([release](const std::vector<ScriptValue>&) -> ScriptValue {
		while (!release->load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
		return ScriptValue::null();
	}, true);
	auto workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({{"id", ScriptValue::fromString("a")}, {"run", blocked}})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	// wait until the task has actually started (running) before canceling, to pin the other=1 window
	ASSERT_TRUE(spinUntil([&] {
		auto workflow = get({workflowId});
		return taskStatus(workflow, "a") == "running";
	}));
	ASSERT_TRUE(cancel({workflowId}).asBool());

	ASSERT_TRUE(spinUntil([&] {
		auto workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "canceled";
	}));
	ASSERT_TRUE(spinUntil([&] {
		std::lock_guard<std::mutex> lock(captureMutex);
		return !finishedPayload.empty();
	}));

	{
		std::lock_guard<std::mutex> lock(captureMutex);
		EXPECT_EQ(finishedPayload.value("status", ""), "canceled");
		const nlohmann::json& counts = finishedPayload.at("tasks");
		EXPECT_EQ(counts.value("canceled", 0), 0);
		EXPECT_EQ(counts.value("other", 0), 1);
		EXPECT_EQ(counts.value("total", 0), 1);
		EXPECT_EQ(taskEvents, 0u);  // not accounted for while running: no task_finished
	}

	// release the worker only after asserting (cooperative cancel does not interrupt
	// the callable body, so the work body must be finite)
	*release = true;
	wingman::EventHub::instance().unsubscribe(subTask);
	wingman::EventHub::instance().unsubscribe(subFin);
}

// ========== subtask output aggregation ==========

// The snapshot aggregates run() return values: Int/Object land in the result
// field; returning null and failed tasks carry no result (failures use the
// error field)
TEST(OrchestrationModuleTest, TaskResultsAggregateIntoSnapshot) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	auto workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", callable([] { return ScriptValue::fromInt(42); })}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", callable([] {
					return ScriptValue::fromObject({{"x", ScriptValue::fromString("v")}});
				})}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("c")},
				{"run", callable([] { return ScriptValue::null(); })}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("d")},
				{"run", callable([]() -> ScriptValue { throw std::runtime_error("no result"); })}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	ScriptValue workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "failed";
	}));

	ASSERT_EQ(taskStatus(workflow, "a"), "succeeded");
	ASSERT_EQ(taskStatus(workflow, "b"), "succeeded");
	ASSERT_EQ(taskStatus(workflow, "c"), "succeeded");
	ASSERT_EQ(taskStatus(workflow, "d"), "failed");

	const ScriptValue* tasks = workflow.get("tasks");
	ASSERT_TRUE(tasks && tasks->isArray());
	auto findById = [&](const std::string& id) -> const ScriptValue* {
		for (size_t i = 0; i < tasks->size(); ++i) {
			const ScriptValue& t = tasks->at(i);
			const ScriptValue* tid = t.get("id");
			if (tid && tid->isString() && tid->asString() == id) return &t;
		}
		return nullptr;
	};
	const ScriptValue* ta = findById("a");
	const ScriptValue* tb = findById("b");
	const ScriptValue* tc = findById("c");
	const ScriptValue* td = findById("d");
	ASSERT_NE(ta, nullptr);
	ASSERT_NE(tb, nullptr);
	ASSERT_NE(tc, nullptr);
	ASSERT_NE(td, nullptr);

	// Int output aggregated verbatim
	const ScriptValue* resA = ta->get("result");
	ASSERT_TRUE(resA && resA->isInt());
	EXPECT_EQ(resA->asInt(), 42);
	// Object output aggregated verbatim
	const ScriptValue* resB = tb->get("result");
	ASSERT_TRUE(resB && resB->isObject());
	const ScriptValue* x = resB->get("x");
	ASSERT_TRUE(x && x->isString());
	EXPECT_EQ(x->asString(), "v");
	// returning null: field omitted (same shape as no output)
	EXPECT_EQ(tc->get("result"), nullptr);
	// failed task: no result, has error
	EXPECT_EQ(td->get("result"), nullptr);
	const ScriptValue* errD = td->get("error");
	ASSERT_TRUE(errD && errD->isString());
	EXPECT_EQ(errD->asString(), "no result");
}

// A downstream task reads the upstream output via get_workflow (composition as
// data flow: b = a + 1)
TEST(OrchestrationModuleTest, DownstreamTaskReadsUpstreamResult) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	auto get = findFn(mod, "get_workflow");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(get.name.empty());

	ScriptValue workflowId;  // submit returns before run executes, so capturing by reference is safe
	auto bRun = callable([&]() -> ScriptValue {
		ScriptValue wf = get({workflowId});
		const ScriptValue* tasks = wf.get("tasks");
		if (!tasks || !tasks->isArray()) return ScriptValue::fromInt(-1);
		for (size_t i = 0; i < tasks->size(); ++i) {
			const ScriptValue& t = tasks->at(i);
			const ScriptValue* id = t.get("id");
			if (id && id->isString() && id->asString() == "a") {
				const ScriptValue* res = t.get("result");
				if (res && res->isInt()) return ScriptValue::fromInt(res->asInt() + 1);
			}
		}
		return ScriptValue::fromInt(-1);
	});
	workflowId = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", callable([] { return ScriptValue::fromInt(41); })}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", bRun},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			})
		})}
	})});
	ASSERT_TRUE(workflowId.isString());

	ScriptValue workflow = get({workflowId});
	ASSERT_TRUE(spinUntil([&] {
		workflow = get({workflowId});
		const ScriptValue* status = workflow.get("status");
		return status && status->isString() && status->asString() == "succeeded";
	}));
	ASSERT_EQ(taskStatus(workflow, "b"), "succeeded");

	const ScriptValue* tasks = workflow.get("tasks");
	ASSERT_TRUE(tasks && tasks->isArray());
	for (size_t i = 0; i < tasks->size(); ++i) {
		const ScriptValue& t = tasks->at(i);
		const ScriptValue* id = t.get("id");
		if (id && id->isString() && id->asString() == "b") {
			const ScriptValue* res = t.get("result");
			ASSERT_TRUE(res && res->isInt());
			EXPECT_EQ(res->asInt(), 42);
			return;
		}
	}
	FAIL() << "task b missing from snapshot";
}

