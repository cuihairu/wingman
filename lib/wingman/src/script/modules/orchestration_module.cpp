#include "wingman/event.hpp"
#include "wingman/platform/app_paths.hpp"
#include "wingman/process.hpp"
#include "wingman/script/iscript_engine.hpp"
#include "task_core.hpp"
#include "workflow_ledger.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace wingman {
namespace script {
namespace modules {

namespace {

using task_core::Task;
using task_core::TaskStatus;
using task_core::taskStatusToString;

// A predecessor reaching any of these terminal states counts as a failure,
// propagated (skipped) to all downstream tasks — same failure semantics as
// the task module (failed/canceled/timeout are all terminal failures).
bool isTaskFailureStatus(TaskStatus status) {
	return status == TaskStatus::failed || status == TaskStatus::canceled ||
		status == TaskStatus::timeout;
}

// Truthiness of a branch condition (unified across script languages): Bool by
// value; Null is false; Int/Float non-zero is true; String non-empty is
// true; Array/Object non-empty is true; Callable always true.
// Does not reuse ScriptValue::asBool (non-Bool types fall back to the default
// value, so Int 1 would be misjudged as false).
bool isTruthy(const ScriptValue& v) {
	switch (v.type) {
	case ScriptValue::Type::Null: return false;
	case ScriptValue::Type::Bool: return v.boolVal;
	case ScriptValue::Type::Int: return v.intVal != 0;
	case ScriptValue::Type::Float: return v.floatVal != 0.0;
	case ScriptValue::Type::String: return !v.strVal.empty();
	case ScriptValue::Type::Array: return !v.arrayVal.empty();
	case ScriptValue::Type::Object: return !v.objectVal.empty();
	case ScriptValue::Type::Callable: return true;
	}
	return false;
}

// Scheduler-view states of tasks within a workflow: blocked (dependencies
// unmet) / pending (ready to schedule) / running / skipped (skipped via
// failure propagation from a dependency) / canceled (canceled via
// cancel_workflow, including tasks that never started) / done (accounted;
// terminal state read from the Task core).
// ===== Workflow state ledger =====
// Provisional decision (2026-10-16, see the P3 task-persistence entry in
// docs/development-todo.md): task bodies are non-serializable closures, so
// auto-resume would be fake resume; only the ledger is written, never
// auto-resumed.

// Path resolution: the WINGMAN_WORKFLOW_LEDGER environment variable (full
// path, for test/ops redirection) takes precedence; otherwise
// appDataDir()/workflows.jsonl; if the app data dir is unavailable, an empty
// path disables the ledger entirely.
static WorkflowLedger makeLedger() {
	std::filesystem::path file;
	const char* env = std::getenv("WINGMAN_WORKFLOW_LEDGER");
	if (env && *env) {
		file = env;
	} else {
		const std::filesystem::path data = platform::appDataDir();
		if (!data.empty()) file = data / "workflows.jsonl";
	}
	return WorkflowLedger(std::move(file));
}

// Startup recovery (once per process): runs on this process's first ledger
// access. First access is triggered by the first submit_workflow / history
// call; at that point this process has no in-flight workflows, so any ledger
// entry "submitted without a final state" must be left over from a previous
// run — fill in an interrupted final state and emit an event notification
static void runLedgerRecovery(WorkflowLedger& ledger) {
	std::vector<std::string> interrupted;
	ledger.recoverInterrupted(&interrupted);
	for (const auto& id : interrupted) {
		EventHub::instance().emit("orchestration.interrupted", {{"workflow", id}},
								  "orchestration");
	}
}

WorkflowLedger& workflowLedger() {
	static WorkflowLedger ledger = makeLedger();
	static std::mutex recoveryMutex;
	static bool recovered = false;
	{
		std::lock_guard<std::mutex> lock(recoveryMutex);
		if (!recovered) {
			recovered = true;
			runLedgerRecovery(ledger);
		}
	}
	return ledger;
}

// Process tag (pid + first-start milliseconds, stable within the process):
// disambiguates workflowIds that collide across processes.
// pid comes from the platform layer Process::getCurrentId; no platform
// macros in this layer.
const std::string& processRunTag() {
	static const std::string tag = []() {
		const int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(
							   std::chrono::system_clock::now().time_since_epoch())
							   .count();
		return std::to_string(Process::getCurrentId()) + "-" + std::to_string(ms);
	}();
	return tag;
}

enum class WfState { blocked, pending, running, skipped, canceled, done };

struct WfTask {
	std::string id;
	std::vector<std::string> dependsOn;
	ScriptValue::CallableFunc when;  // branch condition (evaluated once at schedule point, outside lock)
	std::shared_ptr<Task> task;
	WfState state = WfState::blocked;
	bool skippedByCondition = false;  // skipped cause: condition filter chain (not a workflow failure)
	bool announced = false;  // terminal state already broadcast as task_finished (single point: scheduler thread)
};

// Workflow run instance: a single scheduler thread makes scheduling decisions
// (propagation fixpoint, task selection, condition evaluation), dispatching
// each ready task to its own worker thread. In-workflow concurrency is
// bounded by maxParallel (default 1 = serial). Tasks are scheduled only once
// dependencies are satisfied; predecessor failure/cancel propagates skip
// along the dependency graph; tasks whose when condition fails are skipped
// along the condition chain.
class WorkflowRun {
public:
	WorkflowRun(std::string id, std::string name, int maxParallel, std::vector<WfTask> tasks)
		: id_(std::move(id)), name_(std::move(name)), maxParallel_(maxParallel),
		  tasks_(std::move(tasks)) {
		// Tasks without dependencies go straight to the ready state
		for (auto& t : tasks_) {
			if (t.dependsOn.empty()) t.state = WfState::pending;
			idToTask_[t.id] = &t;
		}
	}

	~WorkflowRun() {
		stop();  // defensive teardown; normal path calls WorkflowManager::shutdown
	}

	void start() {
		thread_ = std::thread([this]() { scheduleLoop(); });
	}

	// Cancel: effective only while the workflow has not reached a terminal
	// state. Returns whether a cancel transition happened (unknown/finished
	// workflows always return false — the cancel_workflow contract). Tasks
	// that never started are set to canceled directly; running tasks are
	// canceled cooperatively (Task core semantics). Workflow status is
	// finalized by the scheduler thread after it wakes up.
	bool cancelAll() {
		std::vector<std::shared_ptr<Task>> running;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (status_ != "running") return false;
			cancelRequested_ = true;
			for (auto& t : tasks_) {
				if (t.state == WfState::running) {
					running.push_back(t.task);
				} else if (t.state == WfState::blocked || t.state == WfState::pending) {
					t.state = WfState::canceled;
				}
			}
		}
		// Wake the scheduler thread to finalize (it may be waiting on cond_
		// for a free concurrency slot)
		cond_.notify_all();
		// Cancel running tasks outside the lock (Task methods hold their own
		// locks and no longer emit task.* events)
		for (auto& task : running) task->cancel();
		return true;
	}

	// Shutdown teardown: request cancel + cancel running tasks + join the
	// scheduler thread and all workers. All joins happen outside the lock
	// (workers need mutex_ to settle their accounting).
	void stop() {
		{
			std::lock_guard<std::mutex> lock(mutex_);
			cancelRequested_ = true;
		}
		cond_.notify_all();
		std::vector<std::shared_ptr<Task>> running;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			for (auto& t : tasks_) {
				if (t.state == WfState::running) running.push_back(t.task);
			}
		}
		for (auto& task : running) task->cancel();
		if (thread_.joinable()) thread_.join();
		// Join after moving out: no worker is spawned after cancelRequested_
		// is set (the scheduler rechecks the flag before dispatch, and
		// dispatch and move-out are mutually exclusive under the same lock),
		// so this snapshot is complete
		std::vector<std::thread> toJoin;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			toJoin = std::move(workers_);
		}
		for (auto& th : toJoin) {
			if (th.joinable()) th.join();
		}
	}

	ScriptValue snapshot() const {
		std::lock_guard<std::mutex> lock(mutex_);
		return snapshotLocked();
	}

	const std::string& id() const { return id_; }

	const std::string& name() const { return name_; }

	const std::vector<WfTask>& tasks() const { return tasks_; }

private:
	std::string effectiveStatus(const WfTask& t) const {
		switch (t.state) {
		case WfState::blocked: return "blocked";
		case WfState::pending: return "pending";
		case WfState::running: {
			// Dispatched but not yet accounted: defer to the Task core
			// status — cooperative cancel sets canceled immediately and the
			// snapshot reflects it at once, without waiting for the work
			// body to return naturally (same async semantics as task module)
			const TaskStatus st = t.task->status();
			return st == TaskStatus::running ? "running" : taskStatusToString(st);
		}
		case WfState::skipped: return "skipped";
		case WfState::canceled: return "canceled";
		case WfState::done: return taskStatusToString(t.task->status());
		}
		return "unknown";
	}

	// Predecessor-failure chain root-cause classification: 0=no failure;
	// 1=condition-skip chain (branch filtering, not a workflow failure);
	// 2=failure chain (failed/canceled/timeout and propagated skipped).
	// With mixed predecessors the failure chain takes precedence — any
	// genuine predecessor failure propagates as a failure.
	int depFailureKind(const WfTask& d) const {
		if (d.state == WfState::canceled) return 2;
		if (d.state == WfState::done && isTaskFailureStatus(d.task->status())) return 2;
		if (d.state == WfState::skipped) return d.skippedByCondition ? 1 : 2;
		return 0;
	}

	bool depSucceeded(const WfTask& d) const {
		return d.state == WfState::done && d.task->status() == TaskStatus::succeeded;
	}

	// Caller holds mutex_
	ScriptValue snapshotLocked() const {
		std::vector<ScriptValue> taskVals;
		taskVals.reserve(tasks_.size());
		for (const auto& t : tasks_) {
			std::vector<ScriptValue> deps;
			deps.reserve(t.dependsOn.size());
			for (const auto& dep : t.dependsOn) {
				deps.push_back(ScriptValue::fromString(dep));
			}
			std::unordered_map<std::string, ScriptValue> obj;
			obj["id"] = ScriptValue::fromString(t.id);
			obj["status"] = ScriptValue::fromString(effectiveStatus(t));
			obj["dependsOn"] = ScriptValue::fromArray(std::move(deps));
			// Failed tasks carry an error message (task module semantics:
			// exception message or "Unknown exception")
			if (t.state == WfState::done && t.task->status() == TaskStatus::failed) {
				std::string err = t.task->error();
				if (!err.empty()) obj["error"] = ScriptValue::fromString(err);
			}
			// Aggregate task outputs: accounted successful tasks carry the
			// run() return value (with null ambiguity — returning null looks
			// the same as no output, so the field is omitted; downstream
			// consumers read it via get_workflow)
			if (t.state == WfState::done && t.task->status() == TaskStatus::succeeded) {
				ScriptValue res = t.task->result();
				if (!res.isNull()) obj["result"] = std::move(res);
			}
			taskVals.push_back(ScriptValue::fromObject(std::move(obj)));
		}

		std::unordered_map<std::string, ScriptValue> result;
		result["id"] = ScriptValue::fromString(id_);
		result["name"] = ScriptValue::fromString(name_);
		result["status"] = ScriptValue::fromString(status_);
		result["tasks"] = ScriptValue::fromArray(std::move(taskVals));
		return ScriptValue::fromObject(std::move(result));
	}

	// Final-state ledger record: collect per-task states under the lock
	// (same semantics as the snapshot), write to disk outside the lock.
	// The ledger is write-only and never blocks scheduling; IO failures
	// degrade silently (see workflow_ledger.hpp).
	void persistFinish(const std::string& finalStatus) {
		std::vector<std::pair<std::string, std::string>> statuses;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			for (const auto& t : tasks_) statuses.emplace_back(t.id, effectiveStatus(t));
		}
		workflowLedger().recordFinish(id_, processRunTag(), finalStatus, std::move(statuses));
	}

	// Flow-level event broadcast: emitted at a single point by the scheduler
	// thread (workers only account, never emit), guaranteeing a fully
	// assertable order: started → task_finished... → finished. emit is always
	// outside the lock (subscriber callbacks may reenter query/cancel on
	// this workflow). Skipped tasks from failure propagation or condition
	// filtering do not emit their own task_finished; their count is visible
	// in the tasks counts of the finished event.
	void announceFinishedTasks() {
		std::vector<const WfTask*> batch;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			for (auto& t : tasks_) {
				if (t.state == WfState::done && !t.announced) {
					t.announced = true;
					batch.push_back(&t);
				}
			}
		}
		for (const WfTask* t : batch) {
			const TaskStatus st = t->task->status();  // terminal state no longer changes after accounting
			nlohmann::json payload = {
				{"workflow", id_},
				{"task", t->id},
				{"status", taskStatusToString(st)}
			};
			const std::string err = t->task->error();
			if (!err.empty()) payload["error"] = err;
			EventHub::instance().emit("orchestration.task_finished", payload, "orchestration");
		}
	}

	// Final event: status ∈ succeeded/failed/canceled. Task counts cover
	// the four accounted states (failed includes timeout; other appears only
	// in the cancel window — running, unaccounted tasks whose core terminal
	// state is determined by the snapshot, same "immediate cooperative
	// cancel reflection" semantics).
	void emitFinished(const std::string& status) {
		int succeeded = 0, failed = 0, skipped = 0, canceled = 0, other = 0;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			for (const auto& t : tasks_) {
				switch (t.state) {
				case WfState::skipped: ++skipped; break;
				case WfState::canceled: ++canceled; break;
				case WfState::done:
					if (isTaskFailureStatus(t.task->status())) ++failed;
					else ++succeeded;
					break;
				default: ++other; break;
				}
			}
		}
		EventHub::instance().emit("orchestration.finished", {
			{"workflow", id_},
			{"name", name_},
			{"status", status},
			{"tasks", {
				{"succeeded", succeeded},
				{"failed", failed},
				{"skipped", skipped},
				{"canceled", canceled},
				{"other", other},
				{"total", static_cast<int>(tasks_.size())}
			}}
		}, "orchestration");
	}

	void scheduleLoop() {
		try {
			// Flow-level status events: started fires first; task_finished
			// and finished are both broadcast by this scheduler thread
			// (see the notes on announceFinishedTasks/emitFinished)
			EventHub::instance().emit("orchestration.started", {
				{"workflow", id_},
				{"name", name_}
			}, "orchestration");
			for (;;) {
				// Broadcast task terminal states accounted since the last
				// round (emit outside the lock)
				announceFinishedTasks();
				std::unique_lock<std::mutex> lock(mutex_);
				if (cancelRequested_) {
					finalizeLocked();
					const std::string finalStatus = status_;
					lock.unlock();
					emitFinished(finalStatus);
					persistFinish(finalStatus);
					return;
				}
				// Propagation fixpoint: all dependencies succeeded → blocked
				// promotes to pending; predecessor failure/condition chain →
				// blocked/pending becomes skipped (root cause inherited along
				// the chain, failure chain takes precedence). States advance
				// in one direction only, converging in at most N rounds.
				bool changed = true;
				while (changed) {
					changed = false;
					for (auto& t : tasks_) {
						if (t.state != WfState::blocked && t.state != WfState::pending) continue;
						int worst = 0;
						bool allSucceeded = true;
						for (const auto& dep : t.dependsOn) {
							const WfTask& d = *idToTask_.at(dep);
							worst = std::max(worst, depFailureKind(d));
							if (!depSucceeded(d)) allSucceeded = false;
						}
						if (worst != 0) {
							t.state = WfState::skipped;
							t.skippedByCondition = worst == 1;
							changed = true;
						} else if (allSucceeded && t.state == WfState::blocked) {
							t.state = WfState::pending;
							changed = true;
						}
					}
				}
				if (runningCount_ >= static_cast<size_t>(maxParallel_)) {
					// Concurrency budget exhausted: wait for any worker to
					// finish and free a slot
					cond_.wait(lock);
					continue;
				}
				WfTask* cand = nullptr;
				for (auto& t : tasks_) {
					if (t.state == WfState::pending) {
						cand = &t;
						break;
					}
				}
				if (!cand) {
					if (runningCount_ > 0) {
						// No pending tasks but some still running: wait for
						// workers to finish before advancing downstream tasks
						cond_.wait(lock);
						continue;
					}
					// All terminal: finalize workflow status and wrap up
					// flow-level events (the final batch of task_finished was
					// already broadcast at the top of this loop — no workers
					// in flight, so statuses have been frozen since then)
					finalizeLocked();
					const std::string finalStatus = status_;
					lock.unlock();
					emitFinished(finalStatus);
					persistFinish(finalStatus);
					return;
				}
				// Branch condition evaluated once at the scheduling point,
				// outside the lock (the predicate may reenter query/cancel
				// on this workflow; never call script while holding the lock)
				if (cand->when) {
					ScriptValue::CallableFunc when = std::move(cand->when);
					cand->when = nullptr;  // evaluate only once, even under cancel races
					lock.unlock();
					bool go = true;
					std::string whenErr;
					try {
						go = isTruthy(when({}));
					} catch (const std::exception& e) {
						whenErr = e.what();
					} catch (...) {
						whenErr = "Unknown exception";
					}
					lock.lock();
					// Cancel races within the evaluation window (including the
					// stop path that only sets the flag without changing task
					// states): hand off to the cancel path and guarantee no
					// worker is spawned after cancelRequested_ is set
					if (cancelRequested_ || cand->state != WfState::pending) continue;
					if (!whenErr.empty()) {
						// Condition evaluation exceptions reuse the task module
						// failure semantics: the task lands in failed with the
						// error message and propagates along the dependency
						// graph as a failure chain
						cand->task->fail("when predicate threw: " + whenErr);
						cand->state = WfState::done;
						continue;
					}
					if (!go) {
						// Condition false = branch filtering: becomes
						// condition-chain skipped; successors are propagated
						// along the condition chain by the next fixpoint round
						// (not a workflow failure)
						cand->state = WfState::skipped;
						cand->skippedByCondition = true;
						continue;
					}
				}
				// Dispatch: state accounting and worker spawn happen under the
				// same lock (mutually exclusive with stop's worker move-out,
				// keeping the shutdown snapshot complete); the callable runs
				// outside the lock on the worker thread, with the Task core
				// providing timeout/retry/cancel semantics
				cand->state = WfState::running;
				++runningCount_;
				std::shared_ptr<Task> dispatched = cand->task;
				workers_.emplace_back([this, dispatched]() {
					dispatched->execute();
					{
						std::lock_guard<std::mutex> lock(mutex_);
						for (auto& t : tasks_) {
							if (t.task == dispatched) {
								t.state = WfState::done;
								break;
							}
						}
						--runningCount_;
					}
					// Wake the scheduler thread: free a concurrency slot,
					// advance downstream tasks, or finalize
					cond_.notify_all();
				});
			}
		} catch (...) {
			std::string finalStatus;
			{
				std::lock_guard<std::mutex> lock(mutex_);
				if (status_ == "running") status_ = "failed";
				finalStatus = status_;
			}
			emitFinished(finalStatus);
			persistFinish(finalStatus);
		}
	}

	// Finalize: caller holds mutex_ and has confirmed no tasks remain to
	// run. Condition-chain skipped is normal branch filtering, not a
	// failure; the failure chain (failed/timeout/skipped propagated from
	// failures) counts as failed.
	void finalizeLocked() {
		if (status_ != "running") return;
		if (cancelRequested_) {
			status_ = "canceled";
			return;
		}
		bool allGood = true;
		for (const auto& t : tasks_) {
			if (t.state == WfState::done && t.task->status() == TaskStatus::succeeded) continue;
			if (t.state == WfState::skipped && t.skippedByCondition) continue;
			allGood = false;
			break;
		}
		status_ = allGood ? "succeeded" : "failed";
	}

	mutable std::mutex mutex_;
	std::condition_variable cond_;
	std::string id_;
	std::string name_;
	int maxParallel_ = 1;  // workflow-level concurrency cap (>=1, guaranteed by submit validation)
	size_t runningCount_ = 0;  // currently running task count (incremented by scheduler on dispatch)
	std::vector<WfTask> tasks_;
	std::unordered_map<std::string, const WfTask*> idToTask_;
	std::thread thread_;
	std::vector<std::thread> workers_;  // one per task; stop moves them all out for joining
	bool cancelRequested_ = false;
	std::string status_ = "running";
};

// Workflow manager (process-wide global): submit validation, instance registry, shutdown teardown
class WorkflowManager {
public:
	~WorkflowManager() { shutdown(); }

	void shutdown() {
		std::vector<std::shared_ptr<WorkflowRun>> runs;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			for (const auto& [id, run] : workflows_) runs.push_back(run);
			workflows_.clear();
		}
		for (auto& run : runs) run->stop();
	}

	std::string submit(const std::string& name, int maxParallel, std::vector<WfTask> tasks) {
		std::string workflowId;
		std::shared_ptr<WorkflowRun> run;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			workflowId = "wf-" + std::to_string(nextWorkflowId_++);
			run = std::make_shared<WorkflowRun>(workflowId, name, maxParallel, std::move(tasks));
			workflows_[workflowId] = run;
		}
		// Ledger submit record: snapshot of the task graph (id + dependsOn),
		// callables are not persisted
		std::vector<std::pair<std::string, std::vector<std::string>>> graph;
		for (const auto& t : run->tasks()) graph.emplace_back(t.id, t.dependsOn);
		workflowLedger().recordSubmit(workflowId, processRunTag(), name, maxParallel, graph);
		run->start();
		return workflowId;
	}

	bool cancel(const std::string& workflowId) {
		std::shared_ptr<WorkflowRun> run;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			auto it = workflows_.find(workflowId);
			if (it == workflows_.end()) return false;
			run = it->second;
		}
		return run->cancelAll();
	}

	ScriptValue get(const std::string& workflowId) const {
		std::lock_guard<std::mutex> lock(mutex_);
		auto it = workflows_.find(workflowId);
		if (it == workflows_.end()) return ScriptValue::null();
		return it->second->snapshot();
	}

	std::vector<ScriptValue> getAll() const {
		std::lock_guard<std::mutex> lock(mutex_);
		std::vector<ScriptValue> result;
		result.reserve(workflows_.size());
		for (const auto& [id, run] : workflows_) {
			result.push_back(run->snapshot());
		}
		return result;
	}

private:
	mutable std::mutex mutex_;
	std::unordered_map<std::string, std::shared_ptr<WorkflowRun>> workflows_;
	uint64_t nextWorkflowId_ = 1;
};

// Global workflow manager
WorkflowManager g_workflowManager;

// Submit validation failure: emit an orchestration.error event and return
// null (same shape as the task module's task.error, so scripts can subscribe
// to learn the rejection reason)
ScriptValue rejectWithError(const std::string& reason) {
	EventHub::instance().emit("orchestration.error", {
		{"error", reason}
	}, "orchestration");
	return ScriptValue::null();
}

// Dependency cycle detection (three-color DFS): returns false for both
// self-loops and multi-node cycles
bool hasNoDependencyCycle(const std::vector<WfTask>& tasks) {
	std::unordered_map<std::string, int> color;  // 0 white 1 gray 2 black
	std::function<bool(const WfTask&)> visit = [&](const WfTask& t) -> bool {
		color[t.id] = 1;
		for (const auto& dep : t.dependsOn) {
			const auto it = color.find(dep);
			int c = it == color.end() ? 0 : it->second;
			if (c == 1) return false;  // back edge means a cycle
			if (c == 0) {
				const WfTask* depTask = nullptr;
				for (const auto& cand : tasks) {
					if (cand.id == dep) { depTask = &cand; break; }
				}
				if (!depTask || !visit(*depTask)) return false;
			}
		}
		color[t.id] = 2;
		return true;
	};
	for (const auto& t : tasks) {
		if (color[t.id] == 0 && !visit(t)) return false;
	}
	return true;
}

// Ledger history view (json) → script value: five-type mapping; objects are
// order-insensitive (unordered_map)
ScriptValue jsonToScriptValue(const nlohmann::json& j) {
	switch (j.type()) {
	case nlohmann::json::value_t::null: return ScriptValue::null();
	case nlohmann::json::value_t::boolean: return ScriptValue::fromBool(j.get<bool>());
	case nlohmann::json::value_t::number_integer:
	case nlohmann::json::value_t::number_unsigned:
		return ScriptValue::fromInt(j.get<int64_t>());
	case nlohmann::json::value_t::number_float: return ScriptValue::fromFloat(j.get<double>());
	case nlohmann::json::value_t::string: return ScriptValue::fromString(j.get<std::string>());
	case nlohmann::json::value_t::array: {
		std::vector<ScriptValue> arr;
		arr.reserve(j.size());
		for (const auto& el : j) arr.push_back(jsonToScriptValue(el));
		return ScriptValue::fromArray(std::move(arr));
	}
	case nlohmann::json::value_t::object: {
		std::unordered_map<std::string, ScriptValue> obj;
		for (auto it = j.begin(); it != j.end(); ++it) {
			obj.emplace(it.key(), jsonToScriptValue(it.value()));
		}
		return ScriptValue::fromObject(std::move(obj));
	}
	default: return ScriptValue::null();
	}
}

} // namespace

ModuleDescriptor createOrchestrationModule() {
	ModuleDescriptor mod;
	mod.name = "orchestration";

	// submit_workflow(workflow) -> workflowId | null
	// workflow: {name?: string, maxParallel?: int, tasks: [{id, run,
	//            dependsOn?, when?, timeoutMs?, maxRetries?, backoffMs?,
	//            backoffFactor?}]}
	// Tasks execute on independent worker threads, with in-workflow
	// concurrency bounded by maxParallel (default 1 = serial): run/when must
	// be thread-safe callables (callableThreadSafe — Lua callables are
	// always rejected, see the same gate in the task module).
	// when is evaluated once at the scheduling point after predecessors are
	// satisfied; if it does not hold, the task becomes condition-chain
	// skipped (not a workflow failure); an evaluation exception follows the
	// task module failure semantics and lands in failed.
	// Rejection paths (bad definition/cycle/non-thread-safe callable) emit
	// an orchestration.error event.
	mod.functions.push_back({"submit_workflow", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.empty() || !args[0].isObject()) {
			return rejectWithError("workflow must be an object");
		}
		const ScriptValue& workflow = args[0];

		const ScriptValue* tasksVal = workflow.get("tasks");
		if (!tasksVal || !tasksVal->isArray() || tasksVal->size() == 0) {
			return rejectWithError("workflow.tasks must be a non-empty array");
		}

		std::string name;
		if (const ScriptValue* nameVal = workflow.get("name")) {
			if (!nameVal->isString()) {
				return rejectWithError("workflow.name must be a string");
			}
			name = nameVal->asString();
		}

		// Workflow-level concurrency cap: max concurrently running tasks,
		// default 1 (serial); invalid values (non-integer or < 1) reject the
		// submission
		int maxParallel = 1;
		if (const ScriptValue* mpVal = workflow.get("maxParallel")) {
			maxParallel = static_cast<int>(mpVal->asInt());
			if (maxParallel < 1) {
				return rejectWithError("workflow.maxParallel must be an integer >= 1");
			}
		}

		std::vector<WfTask> tasks;
		std::unordered_set<std::string> seenIds;
		for (size_t i = 0; i < tasksVal->size(); ++i) {
			const ScriptValue& entry = tasksVal->at(i);
			if (!entry.isObject()) {
				return rejectWithError("task[" + std::to_string(i) + "] must be an object");
			}
			const ScriptValue* idVal = entry.get("id");
			if (!idVal || !idVal->isString() || idVal->asString().empty()) {
				return rejectWithError("task[" + std::to_string(i) + "].id must be a non-empty string");
			}
			const ScriptValue* runVal = entry.get("run");
			if (!runVal || !runVal->isCallable()) {
				return rejectWithError("task[" + std::to_string(i) + "].run must be a callable");
			}

			WfTask task;
			task.id = idVal->asString();
			if (!seenIds.insert(task.id).second) {
				return rejectWithError("duplicate task id '" + task.id + "'");
			}

			if (const ScriptValue* depsVal = entry.get("dependsOn")) {
				if (!depsVal->isArray()) {
					return rejectWithError("task[" + std::to_string(i) + "].dependsOn must be an array of task ids");
				}
				for (size_t j = 0; j < depsVal->size(); ++j) {
					const ScriptValue& dep = depsVal->at(j);
					if (!dep.isString() || dep.asString().empty()) {
						return rejectWithError("task[" + std::to_string(i) + "].dependsOn must be an array of task ids");
					}
					task.dependsOn.push_back(dep.asString());
				}
			}

			// Branch condition: gated the same as run — conditions are
			// evaluated on the scheduler thread, so non-thread-safe callables
			// (Lua) are always rejected
			if (const ScriptValue* whenVal = entry.get("when")) {
				if (!whenVal->isCallable()) {
					return rejectWithError("task[" + std::to_string(i) + "].when must be a callable");
				}
				if (!whenVal->callableThreadSafe) {
					return rejectWithError(
						"task '" + idVal->asString() + "': when callable is not thread-safe "
						"(e.g. Lua callables). Conditions evaluate on the scheduler "
						"thread; use a Python callable instead.");
				}
				task.when = whenVal->callableVal;
			}

			// Task execution options share the task module vocabulary and
			// defaults (failure semantics carried over)
			Task::Options opts;
			opts.emitEvents = false;  // per-task task.* events off: observability goes through orchestration.* flow-level events
			if (const ScriptValue* o = entry.get("timeoutMs")) opts.timeoutMs = static_cast<int>(o->asInt());
			if (const ScriptValue* o = entry.get("maxRetries")) opts.maxRetries = static_cast<int>(o->asInt());
			if (const ScriptValue* o = entry.get("backoffMs")) opts.backoffMs = static_cast<int>(o->asInt());
			if (const ScriptValue* o = entry.get("backoffFactor")) opts.backoffFactor = static_cast<float>(o->asFloat());

			// Thread-safety gate: the scheduler thread invokes the callable,
			// so non-thread-safe callables (Lua) are always rejected — same
			// semantics as the task module async path
			if (!runVal->callableThreadSafe) {
				return rejectWithError(
					"task '" + task.id + "': run callable is not thread-safe "
					"(e.g. Lua callables). Workflow tasks execute on a scheduler "
					"thread; use a Python callable instead.");
			}

			task.task = std::make_shared<Task>(task.id, runVal->callableVal, std::move(opts));
			tasks.push_back(std::move(task));
		}

		// Dependency reference and cycle checks
		std::unordered_set<std::string> knownIds(seenIds.begin(), seenIds.end());
		for (const auto& task : tasks) {
			for (const auto& dep : task.dependsOn) {
				if (!knownIds.count(dep)) {
					return rejectWithError("task '" + task.id + "': unknown dependency '" + dep + "'");
				}
			}
		}
		if (!hasNoDependencyCycle(tasks)) {
			return rejectWithError("dependency cycle detected in workflow.tasks");
		}

		return ScriptValue::fromString(g_workflowManager.submit(name, maxParallel, std::move(tasks)));
	}, "workflow:{name?:string, maxParallel?:int, tasks:[{id:string, run:function, dependsOn?:[string], when?:function, timeoutMs?, maxRetries?, backoffMs?, backoffFactor?}]} -> workflowId:string?"});

	// cancel_workflow(workflowId) -> bool
	// Cancel a running workflow: running tasks cancel cooperatively, tasks
	// that never started become canceled directly; unknown IDs or
	// already-finished workflows return false.
	mod.functions.push_back({"cancel_workflow", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.empty() || !args[0].isString()) return ScriptValue::fromBool(false);
		return ScriptValue::fromBool(g_workflowManager.cancel(args[0].asString()));
	}, "workflowId:string -> bool"});

	// get_workflow(workflowId) -> workflow | null
	// Snapshot: {id, name, status: running|succeeded|failed|canceled,
	//        tasks: [{id, status, dependsOn, error?}]}
	// Task statuses: blocked/pending/running/skipped/canceled (scheduler
	// view) + succeeded/failed/timeout (terminal, task module semantics).
	mod.functions.push_back({"get_workflow", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		if (args.empty() || !args[0].isString()) return ScriptValue::null();
		return g_workflowManager.get(args[0].asString());
	}, "workflowId:string -> workflow?"});

	// get_all_workflows() -> [workflow]
	mod.functions.push_back({"get_all_workflows", [](const std::vector<ScriptValue>&) -> ScriptValue {
		return ScriptValue::fromArray(g_workflowManager.getAll());
	}, "() -> {workflow}"});

	// history(limit?=20) -> [{id, name, run, status, startedAt, finishedAt?,
	//                         interrupted?, tasks?}]
	// Final-state ledger query (read-only): workflow submissions and final
	// states go to a JSONL file in the app data dir, queryable after
	// restarts. In-progress entries (submitted without a final state) report
	// status running with no finishedAt and sort first; finished entries
	// after them sort newest finishedAt first. interrupted marks entries
	// left behind by a killed process (synthesized at startup recovery, not
	// the same as a run failure); tasks maps task id → status.
	// For media/recovery trade-offs see the "history ledger" section of
	// docs/api/orchestration.md.
	mod.functions.push_back({"history", [](const std::vector<ScriptValue>& args) -> ScriptValue {
		int limit = 20;
		if (!args.empty() && args[0].isInt()) {
			limit = static_cast<int>(args[0].asInt(limit));
			if (limit < 1) limit = 1;
			if (limit > 500) limit = 500;
		}
		std::vector<ScriptValue> views;
		const auto records = workflowLedger().history(limit);
		views.reserve(records.size());
		for (const auto& rec : records) views.push_back(jsonToScriptValue(rec));
		return ScriptValue::fromArray(std::move(views));
	}, "limit?:int=20 -> [{id, name, run, status, startedAt, finishedAt?, interrupted?, tasks?}]"});

	return mod;
}

} // namespace modules
} // namespace script
} // namespace wingman
