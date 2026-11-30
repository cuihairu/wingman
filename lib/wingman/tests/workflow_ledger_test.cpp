// Workflow state ledger unit tests (workflow_ledger.hpp): exercise the class directly with temp files,
// independent of workflow module assembly or real app data dirs. Covers submit/final-settle accounting,
// startup recovery synthesizing interrupted, history view sort and limit, rotation, bad-line tolerance,

#include <gtest/gtest.h>

#include "script/modules/workflow_ledger.hpp"
#include "wingman/process.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace wingman {
namespace script {
namespace modules {

namespace {

// Each case has its own temp file; the rotation case also clears .old
class WorkflowLedgerFixture : public ::testing::Test {
protected:
	void SetUp() override {
		// Pid in filename: no cross-process overwrite, no residue across runs
		path_ = std::filesystem::temp_directory_path() /
			("wf-ledger-test-" + std::to_string(Process::getCurrentId()) + ".jsonl");
		std::error_code ec;
		std::filesystem::remove(path_, ec);
		std::filesystem::remove(oldPath(), ec);
		ledger_ = std::make_unique<WorkflowLedger>(path_);
	}

	void TearDown() override {
		std::error_code ec;
		std::filesystem::remove(path_, ec);
		std::filesystem::remove(oldPath(), ec);
	}

	void submit(int n) {
		ledger_->recordSubmit("wf-" + std::to_string(n), "run-a",
							  "name" + std::to_string(n), 1, {{"t1", {}}});
	}

	void finish(int n, const std::string& status = "succeeded") {
		ledger_->recordFinish("wf-" + std::to_string(n), "run-a", status, {{"t1", status}});
	}

	std::filesystem::path path_;
	std::filesystem::path oldPath() const { return path_.string() + ".old"; }
	std::unique_ptr<WorkflowLedger> ledger_;
};

// Terminal view field convention: name/startedAt from the submit record, status/finishedAt/tasks from the terminal one
TEST_F(WorkflowLedgerFixture, SubmitAndFinishProduceHistoryView) {
	submit(1);
	finish(1);

	const auto views = ledger_->history(10);
	ASSERT_EQ(views.size(), 1u);
	EXPECT_EQ(views[0]["id"].get<std::string>(), "wf-1");
	EXPECT_EQ(views[0]["run"].get<std::string>(), "run-a");
	EXPECT_EQ(views[0]["name"].get<std::string>(), "name1");
	EXPECT_EQ(views[0]["status"].get<std::string>(), "succeeded");
	EXPECT_EQ(views[0]["tasks"]["t1"].get<std::string>(), "succeeded");
	ASSERT_NE(views[0].find("finishedAt"), views[0].end());
	ASSERT_NE(views[0].find("startedAt"), views[0].end());
	EXPECT_FALSE(views[0]["startedAt"].get<int64_t>() > views[0]["finishedAt"].get<int64_t>());
	EXPECT_EQ(views[0].find("interrupted"), views[0].end());  // Natural terminal state has no interrupted marker
}

// Startup recovery: submitted without final entry -> synthesize interrupted; idempotent; synthesized record stays visible
TEST_F(WorkflowLedgerFixture, RecoverInterruptedSynthesizesAndIsIdempotent) {
	submit(1);

	std::vector<std::string> ids;
	ASSERT_EQ(ledger_->recoverInterrupted(&ids), 1);
	ASSERT_EQ(ids.size(), 1u);
	EXPECT_EQ(ids[0], "wf-1");

	const auto views = ledger_->history(10);
	ASSERT_EQ(views.size(), 1u);
	EXPECT_EQ(views[0]["status"].get<std::string>(), "interrupted");
	EXPECT_TRUE(views[0]["interrupted"].get<bool>());
	EXPECT_EQ(views[0].find("tasks"), views[0].end());  // No task state at the moment of a force-kill

	EXPECT_EQ(ledger_->recoverInterrupted(&ids), 0);  // Already supplemented, no duplicate
	EXPECT_EQ(ids.empty(), true);
}

// In-progress (submitted only) reports running and sorts first; terminals then sort by finishedAt descending
TEST_F(WorkflowLedgerFixture, InFlightFirstThenNewestFinishedFirst) {
	submit(1);
	finish(1);
	submit(2);
	finish(2);

	const auto views = ledger_->history(10);
	ASSERT_EQ(views.size(), 2u);
	EXPECT_EQ(views[0]["id"].get<std::string>(), "wf-2");
	EXPECT_EQ(views[0]["status"].get<std::string>(), "succeeded");
	EXPECT_EQ(views[1]["id"].get<std::string>(), "wf-1");

	submit(3); // Unfinished: pinned to the top, no finishedAt
	const auto inFlight = ledger_->history(10);
	ASSERT_EQ(inFlight.size(), 3u);
	EXPECT_EQ(inFlight[0]["id"].get<std::string>(), "wf-3");
	EXPECT_EQ(inFlight[0]["status"].get<std::string>(), "running");
	EXPECT_EQ(inFlight[0].find("finishedAt"), inFlight[0].end());
}

// limit truncates the window (latest first)
TEST_F(WorkflowLedgerFixture, HistoryLimitTrimsToNewest) {
	for (int n = 1; n <= 5; ++n) {
		submit(n);
		finish(n);
	}

	const auto views = ledger_->history(2);
	ASSERT_EQ(views.size(), 2u);
	EXPECT_EQ(views[0]["id"].get<std::string>(), "wf-5");
	EXPECT_EQ(views[1]["id"].get<std::string>(), "wf-4");
}

// Single file over threshold rotates: entries older than rotation move to .old, history only sees current file
TEST_F(WorkflowLedgerFixture, RotationMovesOldEntriesAside) {
	// Threshold 120 bytes < one submit record (~135 bytes), so the first append triggers rotation --
	// the first record must already be in .old
	WorkflowLedger rotated(path_, 120);
	for (int n = 1; n <= 3; ++n) {
		rotated.recordSubmit("wf-" + std::to_string(n), "run-a",
							 "name" + std::to_string(n), 1, {{"t1", {}}});
		rotated.recordFinish("wf-" + std::to_string(n), "run-a", "succeeded",
							{{"t1", "succeeded"}});
	}

	const auto views = rotated.history(10);
	ASSERT_GE(views.size(), 1u);
	bool seenWf1 = false;
	bool seenWf3 = false;
	for (const auto& v : views) {
		const auto id = v["id"].get<std::string>();
		if (id == "wf-1") seenWf1 = true;
		if (id == "wf-3") seenWf3 = true;
	}
	EXPECT_TRUE(std::filesystem::exists(oldPath())); // Rotation really happened
	EXPECT_TRUE(seenWf3); // The latest entry is always visible
	EXPECT_FALSE(seenWf1); // The oldest entry moved out of the current file
}

// Bad lines skipped: ledger robustness over parse completeness
TEST_F(WorkflowLedgerFixture, MalformedLinesAreSkipped) {
	{
		std::ofstream out(path_, std::ios::app);
		out << "not json at all\n"
			<< "[1, 2, 3]\n";  // Valid JSON without an id field is skipped too
	}
	submit(1);
	finish(1);

	const auto views = ledger_->history(10);
	ASSERT_EQ(views.size(), 1u);
	EXPECT_EQ(views[0]["id"].get<std::string>(), "wf-1");
}

// app data dir unavailable = empty path: whole thing degrades to no-op, no write and no read
TEST_F(WorkflowLedgerFixture, EmptyPathDisablesLedger) {
	WorkflowLedger disabled;
	disabled.recordSubmit("wf-1", "run-a", "a", 1, {{"t1", {}}});
	disabled.recordFinish("wf-1", "run-a", "succeeded", {{"t1", "succeeded"}});
	EXPECT_EQ(disabled.recoverInterrupted(), 0);
	EXPECT_TRUE(disabled.history(10).empty());
}

// Run identifier distinguishes workflowIds across processes (each process nextWorkflowId starts at 1)
TEST_F(WorkflowLedgerFixture, CrossProcessDuplicateIdsStayDistinct) {
	submit(1);
	finish(1);
	ledger_->recordSubmit("wf-1", "run-b", "name1", 1, {{"t1", {}}}); // Same id, different process
	ledger_->recordFinish("wf-1", "run-b", "succeeded", {{"t1", "succeeded"}});

	const auto views = ledger_->history(10);
	ASSERT_EQ(views.size(), 2u);
	EXPECT_EQ(views[0]["run"].get<std::string>(), "run-b"); // New process first
	EXPECT_EQ(views[1]["run"].get<std::string>(), "run-a");
	EXPECT_EQ(views[0]["status"].get<std::string>(), "succeeded");
	EXPECT_EQ(views[1]["status"].get<std::string>(), "succeeded");

	// Only runs submitted but not finalized are synthesized as interrupted; terminal runs are unaffected
	ledger_->recordSubmit("wf-1", "run-c", "name1", 1, {{"t1", {}}});
	std::vector<std::string> ids;
	ASSERT_EQ(ledger_->recoverInterrupted(&ids), 1);
	EXPECT_EQ(ids[0], "wf-1");
	EXPECT_EQ(ledger_->history(10).size(), 3u);
}

} // namespace
} // namespace modules
} // namespace script
} // namespace wingman
