#pragma once

// Workflow state ledger (append-only JSONL): records workflow submissions and
// final outcomes into the app data directory for post-mortem querying after a
// process restart. Design trade-offs (decided during the 2026-10-16 inspection
// pass, see the docs/development-todo.md P3 task-persistence entry):
//   * Medium = single-file JSONL append, zero new dependencies; a file over the
//     threshold rotates to .old.
//   * Semantics = record-only, no automatic recovery. v1 task bodies are
//     Lua/Python closures and cannot be serialized; after restart there is no
//     executable body — automatic replay would be a "fake recovery", so it is
//     not done. Instead, startup recovery synthesizes an interrupted final
//     outcome back into the ledger for entries left over by the previous run
//     with "a submit but no finish" (interrupted != failed, distinguishable
//     from a run failure), visible to the query surface.
//   * Content = task ids / dependency graph / status; run() result payloads are
//     not recorded (results may hold closure references or large objects, and
//     under snapshot semantics they are already queryable via the event bus).
//   * All IO failures degrade silently: the ledger must never break workflow
//     execution.
//   * The run field = process identity (pid + start milliseconds), to
//     distinguish the same workflowId reused across processes
//     (nextWorkflowId starts at 1 per process).

#include <nlohmann/json.hpp>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace wingman {
namespace script {
namespace modules {

class WorkflowLedger {
public:
	static constexpr uint64_t kDefaultMaxFileBytes = 8 * 1024 * 1024;

	// An empty file path disables the ledger entirely (app data directory
	// unavailable); all methods become no-ops.
	WorkflowLedger(std::filesystem::path file = std::filesystem::path(),
				   uint64_t maxFileBytes = kDefaultMaxFileBytes)
		: file_(std::move(file)), maxFileBytes_(maxFileBytes) {}

	// Submission record: graph = task id -> dependsOn (dependency graph at submission time)
	void recordSubmit(const std::string& id, const std::string& run, const std::string& name,
					 int maxParallel,
					 const std::vector<std::pair<std::string, std::vector<std::string>>>& graph) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (file_.empty()) return;
		nlohmann::json arr;
		for (const auto& [taskId, deps] : graph) {
			nlohmann::json depsArr;
			for (const auto& d : deps) depsArr.push_back(d);
			arr.push_back({{"id", taskId}, {"dependsOn", std::move(depsArr)}});
		}
		appendLine({{"t", "submit"}, {"run", run}, {"id", id}, {"name", name},
					{"maxParallel", maxParallel}, {"ts", nowMs()}, {"graph", std::move(arr)}});
	}

	// Final outcome record: tasks = task id -> status string (matching the snapshot convention)
	void recordFinish(const std::string& id, const std::string& run, const std::string& status,
					  const std::vector<std::pair<std::string, std::string>>& tasks) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (file_.empty()) return;
		nlohmann::json obj;
		for (const auto& [taskId, st] : tasks) obj[taskId] = st;
		appendLine({{"t", "finish"}, {"run", run}, {"id", id}, {"status", status},
					{"ts", nowMs()}, {"tasks", std::move(obj)}});
	}

	// Startup recovery: synthesize an interrupted final outcome back into the
	// ledger for entries with "a submit but no finish"; returns the number of
	// entries synthesized (idempotent — the second call has nothing left to
	// repair and always returns 0). When outIds is non-null, returns the ids of
	// the workflows that were synthesized (for the caller to emit notifications).
	int recoverInterrupted(std::vector<std::string>* outIds = nullptr) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (outIds) outIds->clear();  // Idempotent: caller may reuse the container without stale results
		if (file_.empty()) return 0;
		const std::vector<Entry> entries = readEntries();
		std::vector<std::pair<std::string, std::string>> missing;  // (run, id)
		for (const auto& e : entries) {
			if (!e.finish && e.submit) missing.emplace_back(e.run, e.id);
		}
		for (const auto& [run, id] : missing) {
			if (outIds) outIds->push_back(id);
			appendLine({{"t", "finish"}, {"run", run}, {"id", id}, {"status", "interrupted"},
						{"ts", nowMs()}, {"synthesized", true}});
		}
		return static_cast<int>(missing.size());
	}

	// Query view of final outcomes, newest first: {id, name, run, status,
	// startedAt?, finishedAt?, interrupted?, tasks?}. In-flight entries (submit
	// only, no final outcome) report status running without finishedAt and sort first.
	std::vector<nlohmann::json> history(int limit = 20) const {
		std::lock_guard<std::mutex> lock(mutex_);
		// Views carry an append sequence number (readEntries already merges in
		// file append order): the ledger often appends repeatedly within one
		// loop iteration, millisecond timestamps collide a lot, and the sequence
		// number breaks ties.
		std::vector<View> views;
		int64_t seq = 0;
		for (const auto& e : readEntries()) {
			nlohmann::json v = {{"id", e.id}, {"run", e.run}};
			if (e.submit) {
				v["name"] = e.submit->value("name", "");
				v["startedAt"] = e.submit->value("ts", int64_t{0});
			}
			View view;
			view.seq = seq++;
			if (e.finish) {
				v["status"] = e.finish->value("status", "unknown");
				view.finishedAt = e.finish->value("ts", int64_t{0});
				v["finishedAt"] = view.finishedAt;
				if (e.finish->value("synthesized", false)) v["interrupted"] = true;
				const nlohmann::json& tasks = e.finish->value("tasks", nlohmann::json::object());
				if (!tasks.empty()) v["tasks"] = tasks;
			} else {
				view.finishedAt = 0;  // In-flight entry has no finish time; excluded from time ordering
				v["status"] = "running";
			}
			view.v = std::move(v);
			views.push_back(std::move(view));
		}
		// In-flight entries (submit only, no final outcome) always sort first;
		// the rest order by finish time descending, and equal timestamps take the
		// later append sequence (appended later = more recent).
		std::stable_sort(views.begin(), views.end(), [](const View& a, const View& b) {
			const bool aInFlight = a.finishedAt == 0;
			const bool bInFlight = b.finishedAt == 0;
			if (aInFlight != bInFlight) return aInFlight;
			if (a.finishedAt != b.finishedAt) return a.finishedAt > b.finishedAt;
			return a.seq > b.seq;
		});
		if (limit > 0 && static_cast<int>(views.size()) > limit) {
			views.resize(static_cast<size_t>(limit));
		}
		std::vector<nlohmann::json> out;
		out.reserve(views.size());
		for (auto& view : views) out.push_back(std::move(view.v));
		return out;
	}

	const std::filesystem::path& path() const { return file_; }

private:
	struct Entry {
		std::string run;
		std::string id;
		std::optional<nlohmann::json> submit;
		std::optional<nlohmann::json> finish;
	};

	// View used for history sorting: finishedAt=0 means in flight (no final outcome)
	struct View {
		int64_t finishedAt = 0;
		int64_t seq = 0;
		nlohmann::json v;
	};

	static int64_t nowMs() {
		return std::chrono::duration_cast<std::chrono::milliseconds>(
				   std::chrono::system_clock::now().time_since_epoch())
			.count();
	}

	// Append one JSON line (rotate first when over the threshold)
	void appendLine(const nlohmann::json& line) {
		try {
			if (maxFileBytes_ > 0) {
				std::error_code ec;
				std::filesystem::path old = file_;
				old += ".old";
				const std::uintmax_t size =
					std::filesystem::exists(file_, ec) ? std::filesystem::file_size(file_, ec) : 0;
				if (size >= maxFileBytes_) {
					std::filesystem::remove(old, ec);
					std::filesystem::rename(file_, old, ec);
				}
			}
			std::filesystem::create_directories(file_.parent_path());
			std::ofstream out(file_, std::ios::app);
			if (!out) return;
			out << line.dump() << "\n";
		} catch (const std::exception& e) {
			spdlog::warn("workflow ledger append failed: {}", e.what());
		}
	}

	std::vector<Entry> readEntries() const {
		std::vector<Entry> entries;
		std::error_code ec;
		if (!std::filesystem::exists(file_, ec)) return entries;
		std::ifstream in(file_);
		if (!in) return entries;
		std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		size_t lineStart = 0;
		while (lineStart < text.size()) {
			size_t end = text.find('\n', lineStart);
			const bool last = end == std::string::npos;
			if (last) end = text.size();
			const std::string line = text.substr(lineStart, end - lineStart);
			if (!line.empty()) {
				try {
					const nlohmann::json j = nlohmann::json::parse(line);
					if (j.contains("id")) {
						Entry e;
						e.run = j.value("run", "");
						e.id = j["id"].get<std::string>();
						if (j.value("t", "") == "submit") e.submit = j;
						else if (j.value("t", "") == "finish") e.finish = j;
						entries.push_back(std::move(e));
					}
				} catch (...) {
					// Skip bad lines: ledger robustness over parse completeness
				}
			}
			if (last) break;
			lineStart = end + 1;
		}
		// Merge into unique run+id entries: keep the first submit and the last
		// finish (append order is chronological order)
		std::vector<Entry> merged;
		for (const auto& e : entries) {
			bool found = false;
			for (auto& m : merged) {
				if (m.run == e.run && m.id == e.id) {
					if (e.submit) m.submit = e.submit;
					if (e.finish) m.finish = e.finish;
					found = true;
					break;
				}
			}
			if (!found) merged.push_back(e);
		}
		return merged;
	}

	std::filesystem::path file_;
	uint64_t maxFileBytes_;
	mutable std::mutex mutex_;
};

} // namespace modules
} // namespace script
} // namespace wingman
