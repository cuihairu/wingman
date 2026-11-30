#include "orchestration_test_helpers.hpp"

// ========== submission validation ==========

TEST(OrchestrationModuleTest, SubmitRejectsMalformedDefinitions) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	ASSERT_FALSE(submit.name.empty());

	// missing args / non-object / tasks missing / tasks empty array
	ASSERT_TRUE(submit({}).isNull());
	ASSERT_TRUE(submit({ScriptValue::fromString("nope")}).isNull());
	ASSERT_TRUE(submit({ScriptValue::fromObject({})}).isNull());
	ASSERT_TRUE(submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({})}
	})}).isNull());
}

TEST(OrchestrationModuleTest, SubmitRejectsMalformedTaskEntries) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	ASSERT_FALSE(submit.name.empty());

	// task is not an object
	ASSERT_TRUE(submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({ScriptValue::fromInt(1)})}
	})}).isNull());

	// missing id / id not a string
	ASSERT_TRUE(submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({ScriptValue::fromObject({
			{"run", callable([] { return ScriptValue::null(); })}
		})})}
	})}).isNull());

	// missing run / run not callable
	ASSERT_TRUE(submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({ScriptValue::fromObject({
			{"id", ScriptValue::fromString("a")}
		})})}
	})}).isNull());
	ASSERT_TRUE(submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({ScriptValue::fromObject({
			{"id", ScriptValue::fromString("a")},
			{"run", ScriptValue::fromInt(7)}
		})})}
	})}).isNull());

	// dependsOn not an array / contains non-string elements
	ASSERT_TRUE(submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({ScriptValue::fromObject({
			{"id", ScriptValue::fromString("a")},
			{"run", callable([] { return ScriptValue::null(); })},
			{"dependsOn", ScriptValue::fromString("x")}
		})})}
	})}).isNull());
	ASSERT_TRUE(submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({ScriptValue::fromObject({
			{"id", ScriptValue::fromString("a")},
			{"run", callable([] { return ScriptValue::null(); })},
			{"dependsOn", ScriptValue::fromArray({ScriptValue::fromInt(1)})}
		})})}
	})}).isNull());

	// duplicate id
	ASSERT_TRUE(submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", callable([] { return ScriptValue::null(); })}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", callable([] { return ScriptValue::null(); })}
			})
		})}
	})}).isNull());
}

TEST(OrchestrationModuleTest, SubmitRejectsUnknownDependency) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	ASSERT_FALSE(submit.name.empty());

	auto id = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({ScriptValue::fromObject({
			{"id", ScriptValue::fromString("a")},
			{"run", callable([] { return ScriptValue::null(); })},
			{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("ghost")})}
		})})}
	})});
	ASSERT_TRUE(id.isNull());
}

TEST(OrchestrationModuleTest, SubmitRejectsDependencyCycles) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	ASSERT_FALSE(submit.name.empty());

	auto run = callable([] { return ScriptValue::null(); });

	// self-dependency
	auto selfDep = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({ScriptValue::fromObject({
			{"id", ScriptValue::fromString("a")},
			{"run", run},
			{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
		})})}
	})});
	ASSERT_TRUE(selfDep.isNull());

	// two-node cycle a->b->a
	auto twoNode = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", run},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("b")})}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", run},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			})
		})}
	})});
	ASSERT_TRUE(twoNode.isNull());

	// three-node cycle a->b->c->a (a's dependsOn lists c; DFS starting at a should hit the back edge)
	auto threeNode = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", run},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("b")})}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", run},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("c")})}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("c")},
				{"run", run},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			})
		})}
	})});
	ASSERT_TRUE(threeNode.isNull());
}

TEST(OrchestrationModuleTest, SubmitRejectsNonThreadSafeCallable) {
	auto mod = createOrchestrationModule();
	auto submit = findFn(mod, "submit_workflow");
	ASSERT_FALSE(submit.name.empty());

	// subscribe to orchestration.error rejection events (payload {"error": reason})
	std::atomic<int> errorEvents{0};
	std::string lastError;
	std::mutex errorMutex;
	auto sub = wingman::EventHub::instance().subscribe("orchestration.error",
		[&](const wingman::EventMessage& msg) {
			errorEvents++;
			std::lock_guard<std::mutex> lock(errorMutex);
			lastError = msg.payload.value("error", "");
		},
		"orchestration-test");

	// threadSafe=false simulates a Lua callable (fromCallable's second arg defaults to false)
	auto luaLike = ScriptValue::fromCallable([](const std::vector<ScriptValue>&) -> ScriptValue {
		return ScriptValue::null();
	});

	auto id = submit({ScriptValue::fromObject({
		{"tasks", ScriptValue::fromArray({ScriptValue::fromObject({
			{"id", ScriptValue::fromString("a")},
			{"run", luaLike}
		})})}
	})});
	ASSERT_TRUE(id.isNull());
	ASSERT_EQ(errorEvents.load(), 1);
	{
		std::lock_guard<std::mutex> lock(errorMutex);
		ASSERT_FALSE(lastError.empty());
	}

	wingman::EventHub::instance().unsubscribe(sub);
}


// ========== history ledger (submit/terminal persistence + startup recovery) ==========
// Ledger path redirection: before this process first accesses the ledger, point
// WINGMAN_WORKFLOW_LEDGER at a temp file so tests never write to the real app
// data directory. Static initialization completes before main, independent of
// the execution order of any TEST in this TU.
namespace {

std::string ledgerTestFile() {
	std::string file;
	try {
		const std::filesystem::path p = std::filesystem::temp_directory_path() /
			("wf-ledger-test-" + std::to_string(wingman::Process::getCurrentId()) + ".jsonl");
		std::error_code ec;
		std::filesystem::remove(p, ec);
		file = p.string();
	} catch (...) {
		// if no temp directory is available, don't change the env var; the singleton falls back to the app data directory
	}
	return file;
}

struct LedgerEnvGuard {
	LedgerEnvGuard() {
		const std::string file = ledgerTestFile();
		if (!file.empty()) {
#ifdef _WIN32
			_putenv_s("WINGMAN_WORKFLOW_LEDGER", file.c_str());
#else
			setenv("WINGMAN_WORKFLOW_LEDGER", file.c_str(), 0);
#endif
		}
	}
};

const LedgerEnvGuard g_ledgerEnvGuard;

} // namespace

TEST(OrchestrationModuleTest, HistoryRegisteredWithSignature) {
	auto mod = createOrchestrationModule();
	const auto history = findFn(mod, "history");
	ASSERT_FALSE(history.name.empty());
	EXPECT_NE(history.signature.find("limit"), std::string::npos);
}

TEST(OrchestrationModuleTest, SubmittedWorkflowPersistsToHistory) {
	auto mod = createOrchestrationModule();
	const auto submit = findFn(mod, "submit_workflow");
	const auto get = findFn(mod, "get_workflow");
	const auto history = findFn(mod, "history");
	ASSERT_FALSE(submit.name.empty());
	ASSERT_FALSE(history.name.empty());

	const ScriptValue aRun = callable([] { return ScriptValue::fromInt(3); });
	const ScriptValue bRun = callable([] { return ScriptValue::fromInt(7); });
	const ScriptValue definition = ScriptValue::fromObject({
		{"name", ScriptValue::fromString("ledger-check")},
		{"tasks", ScriptValue::fromArray({
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("a")},
				{"run", aRun},
				{"dependsOn", ScriptValue::fromArray({})}
			}),
			ScriptValue::fromObject({
				{"id", ScriptValue::fromString("b")},
				{"run", bRun},
				{"dependsOn", ScriptValue::fromArray({ScriptValue::fromString("a")})}
			})
		})}
	});

	const ScriptValue workflowId = submit({definition});
	ASSERT_TRUE(workflowId.isString());

	EXPECT_TRUE(spinUntil([&] {
		const ScriptValue snap = get({workflowId});
		const ScriptValue* status = snap.get("status");
		return status && status->isString() && status->asString() == "succeeded";
	}));

	// terminal ledger persistence is async with the scheduling thread: poll until this workflow's terminal record appears
	const std::string want = workflowId.asString();
	EXPECT_TRUE(spinUntil([&] {
		const ScriptValue records = history({ScriptValue::fromInt(500)});
		if (!records.isArray()) return false;
		for (size_t i = 0; i < records.size(); ++i) {
			const ScriptValue rec = records.at(i);
			const ScriptValue* id = rec.get("id");
			if (!id || !id->isString() || id->asString() != want) continue;
			const ScriptValue* status = rec.get("status");
			if (!status || !status->isString() || status->asString() != "succeeded") return false;
			const ScriptValue* tasks = rec.get("tasks");
			if (!tasks) return false;
			const ScriptValue* taskB = tasks->get("b");
			return taskB && taskB->isString() && taskB->asString() == "succeeded";
		}
		return false;
	}));

	// default limit in effect: the view is non-empty and every item carries status
	const ScriptValue small = history({});
	ASSERT_TRUE(small.isArray());
	EXPECT_GT(small.size(), 0u);
	for (size_t i = 0; i < small.size(); ++i) {
		EXPECT_TRUE(small.at(i).get("status")) << "view " << i << " missing status";
	}
}
