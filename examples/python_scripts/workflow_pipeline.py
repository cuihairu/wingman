# Wingman workflow orchestration example
# orchestration.submit_workflow: task dependencies (dependsOn), branch
# conditions (when), concurrency limits (maxParallel), and output aggregation
# (the upstream result is read via get_workflow).
#
# Note: run/when must be thread-safe callable bodies — a plain Python function
# works; a Lua function body is rejected at submission (an orchestration.error
# event is emitted), which is why the workflow orchestration example ships
# Python only.
# Rejection paths (bad definition / dependency cycle / illegal maxParallel)
# return None, with the reason visible on the event bus.
#
# Sandbox note: scripts run sandboxed by default and imports only allow
# wingman — poll waits with wingman.util.sleep(milliseconds); do not import
# time.

import wingman

print("=== Workflow Orchestration Example ===")

# ========== Define tasks ==========

# An upstream task may return any ScriptValue (Int/String/Object...), stored
# as-is into the snapshot's result field
def fetch():
    return {"items": [1, 2, 3], "source": "demo"}

# Downstream tasks read the upstream result via get_workflow inside run to
# compose data flow
def process():
    snap = wingman.orchestration.get_workflow(wf_id)
    upstream = next(t for t in snap["tasks"] if t["id"] == "fetch")
    return sum(upstream["result"]["items"])

# when guard: evaluated once at the scheduling point after dependencies are
# satisfied; False follows the conditional chain into skipped (not a failure)
def should_report():
    return True

def report():
    snap = wingman.orchestration.get_workflow(wf_id)
    for t in snap["tasks"]:
        if t["id"] == "process":
            print(f"reporting process result: {t['result']}")
    return "reported"

wf_id = wingman.orchestration.submit_workflow({
    "name": "demo-pipeline",
    "maxParallel": 1,  # default 1 (serial); when >1 dependency edges still take precedence over the concurrency limit
    "tasks": [
        {"id": "fetch", "run": fetch, "timeoutMs": 5000},
        {"id": "process", "run": process, "dependsOn": ["fetch"]},
        {"id": "report", "run": report, "dependsOn": ["process"], "when": should_report},
        # Branching example: tasks whose condition fails are skipped along
        # the dependency chain, and the workflow still ends as succeeded
        {"id": "report_zh", "run": report, "dependsOn": ["process"],
         "when": lambda: False},
    ],
})

if wf_id is None:
    print("workflow rejected (check orchestration.error events)")
    raise SystemExit(1)

print("workflowId =", wf_id)

# ========== Poll until settled ==========

while True:
    snap = wingman.orchestration.get_workflow(wf_id)
    if snap["status"] in ("succeeded", "failed", "canceled"):
        break
    wingman.util.sleep(100)

print("--- Snapshot ---")
print("status =", snap["status"])
for t in snap["tasks"]:
    extra = f" result={t['result']}" if "result" in t else ""
    extra += f" error={t['error']}" if "error" in t else ""
    print(f"  {t['id']}: {t['status']}{extra}")

# ========== Rejection path example ==========

# Unknown upstream reference: rejected at submission
bad = wingman.orchestration.submit_workflow({
    "tasks": [{"id": "a", "run": fetch, "dependsOn": ["ghost"]}],
})
print("bad definition submission returned:", bad)  # None

print("=== Done ===")
