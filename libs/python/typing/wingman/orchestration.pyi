from __future__ import annotations

# Workflows execute locally inside the runtime: submit_workflow returns a
# workflowId immediately, a single scheduler thread makes the scheduling
# decisions, and ready tasks are dispatched to independent worker threads for
# execution. Concurrency within a workflow is bounded by maxParallel
# (default 1 = serial; <1 is rejected on submission). run/when must be
# thread-safe callable bodies (Python functions; Lua callables are rejected on
# submission and emit an orchestration.error event). Rejection paths
# (bad definition / dependency cycle / illegal maxParallel / non-thread-safe
# callable) all return None and emit an orchestration.error event (payload
# {"error": reason}).
#
# workflow definition: {name?: str, maxParallel?: int, tasks: [{id: str,
#   run: callable, dependsOn?: [str], when?: callable, timeoutMs?: int,
#   maxRetries?: int, backoffMs?: int, backoffFactor?: float}]}
# - dependsOn is the set of prerequisite task ids (scheduling only after all
#   prerequisites have succeeded; duplicate ids, unknown prerequisites,
#   self-dependencies, and dependency cycles are rejected on submission).
# - timeoutMs/maxRetries/backoffMs/backoffFactor share the same vocabulary and
#   defaults as task.submit (30000/0/500/2.0).
# - when is the branch condition, evaluated once at the scheduling point after
#   prerequisites are met (outside the lock; the predicate may re-enter
#   get_workflow/cancel_workflow): truthy semantics are Bool by value,
#   Int/Float by non-zero, String/Array/Object by non-empty, Null false; when
#   not satisfied it falls into the condition chain's skipped (branch filtering,
#   not a workflow failure), and downstream tasks are skipped along the
#   dependency chain; on mixed prerequisites the failure chain takes precedence.
#   A predicate evaluation exception lands the task as failed per the task
#   module semantics (error "when predicate threw: ...").

# Task states: blocked (prerequisites unmet) / pending (ready, awaiting
# scheduling) / running (executing; cooperative cancellation is reflected
# immediately as canceled without waiting for the body to return) / skipped
# (propagated along the failure or condition chain; the snapshot does not
# distinguish the cause) / canceled (cancelled by cancel_workflow, including
# not-yet-started tasks) / succeeded / failed / timeout (terminal states, task
# module semantics).
# Workflow states: running / succeeded (all tasks succeeded, or the condition
# chain skipped) / failed (a failure-chain task exists: failed/timeout and the
# skipped they propagated) / canceled (finalized after a cancel_workflow
# request; running tasks are cooperatively canceled and the workers wind down
# in the background).
# get_workflow/get_all_workflows return snapshots:
# {id: str, name: str, status: str, tasks: [{id, status, dependsOn, error?, result?}]},
# error is carried only by failed tasks (the exception message, task module
# semantics); result is carried only by successfully accounted tasks
# (the raw return value of run() aggregated; if it returns null the field is
# omitted), and downstream tasks can read upstream outputs via get_workflow to
# implement data flow.
# Terminal workflows stay resident in the registry until the process exits
# (v1 does not auto-clean up).

# History ledger: submissions and terminal outcomes are recorded as JSONL in
# the app data directory (the ledger path can be redirected via the
# WINGMAN_WORKFLOW_LEDGER environment variable; the ledger is disabled when the
# app data directory is unavailable). Task bodies are script closures and cannot
# be serialized, so workflows are only logged and never auto-restored — on restart
# the process adds one interrupted terminal entry for any leftover in-flight
# items (done once, executed on the first submit_workflow/history access, while
# emitting an orchestration.interrupted event), without re-running the
# workflow. history returns a view, newest first:
# {id, name, run, status, startedAt, finishedAt?, interrupted?, tasks?},
# in-progress (submission-only) entries report running without finishedAt and
# are pinned at the top; run distinguishes ids reused across processes.

def submit_workflow(workflow: dict) -> str | None: ...
def cancel_workflow(workflowId: str) -> bool: ...
def get_workflow(workflowId: str) -> dict | None: ...
def get_all_workflows() -> list[dict]: ...
def history(limit: int = 20) -> list[dict]: ...
