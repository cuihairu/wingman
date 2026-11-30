package workflow

import (
	"context"
	"encoding/json"
	"errors"
	"strings"
	"testing"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/scripts"
)

// ---------- Pure functions: condition evaluation ----------

func TestEvaluateConditionExpression(t *testing.T) {
	ok, msg, err := evaluateCondition(map[string]any{"expression": true})
	if err != nil || !ok || msg != "condition matched" {
		t.Errorf("expression true: ok=%v msg=%q err=%v", ok, msg, err)
	}
	ok, msg, err = evaluateCondition(map[string]any{"expression": "false"})
	if err != nil || ok || msg != "condition expression is false" {
		t.Errorf("expression false: ok=%v msg=%q err=%v", ok, msg, err)
	}
	if _, _, err := evaluateCondition(map[string]any{"expression": "not-bool"}); err == nil {
		t.Error("non-boolean expression should error")
	}
}

func TestEvaluateConditionTruthyFalsy(t *testing.T) {
	ok, _, err := evaluateCondition(map[string]any{"value": "yes"})
	if err != nil || !ok {
		t.Errorf("truthy: ok=%v err=%v", ok, err)
	}
	ok, _, err = evaluateCondition(map[string]any{"value": ""})
	if err != nil || ok {
		t.Errorf("empty string is falsy: ok=%v err=%v", ok, err)
	}
	ok, _, err = evaluateCondition(map[string]any{"actual": 0})
	if err != nil || ok {
		t.Errorf("zero is falsy: ok=%v err=%v", ok, err)
	}
	if _, _, err := evaluateCondition(map[string]any{"value": struct{}{}}); err == nil {
		t.Error("non-boolean-compatible value should error")
	}
	ok, _, err = evaluateCondition(map[string]any{"value": "off", "operator": "falsy"})
	if err != nil || !ok {
		t.Errorf("falsy of off: ok=%v err=%v", ok, err)
	}
	if _, _, err := evaluateCondition(map[string]any{"value": struct{}{}, "operator": "falsy"}); err == nil {
		t.Error("falsy of non-boolean value should error")
	}
}

func TestEvaluateConditionEquality(t *testing.T) {
	ok, _, err := evaluateCondition(map[string]any{"value": 5, "operator": "eq", "expected": 5})
	if err != nil || !ok {
		t.Errorf("eq numbers: ok=%v err=%v", ok, err)
	}
	ok, _, err = evaluateCondition(map[string]any{"value": "5", "operator": "=", "expected": 5})
	if err != nil || !ok {
		t.Errorf("eq mixed types should coerce: ok=%v err=%v", ok, err)
	}
	ok, _, err = evaluateCondition(map[string]any{"value": true, "operator": "==", "expected": true})
	if err != nil || !ok {
		t.Errorf("eq bools: ok=%v err=%v", ok, err)
	}
	ok, _, err = evaluateCondition(map[string]any{"value": "a", "operator": "ne", "expected": "b"})
	if err != nil || !ok {
		t.Errorf("ne: ok=%v err=%v", ok, err)
	}
	if _, _, err := evaluateCondition(map[string]any{"value": 1, "operator": "eq"}); err == nil {
		t.Error("eq without expected should error")
	}
	if _, _, err := evaluateCondition(map[string]any{"value": 1, "operator": "ne"}); err == nil {
		t.Error("ne without expected should error")
	}
}

func TestEvaluateConditionComparisons(t *testing.T) {
	cases := []struct {
		op       string
		value    any
		expected any
		want     bool
	}{
		{"gt", 5, 4, true},
		{"gt", 5, 5, false},
		{"gte", 5, 5, true},
		{"gte", 4, 5, false},
		{"lt", 4, 5, true},
		{"lt", 5, 4, false},
		{"lte", 4, 4, true},
		{"lte", 5, 4, false},
	}
	for _, tc := range cases {
		ok, _, err := evaluateCondition(map[string]any{"value": tc.value, "operator": tc.op, "expected": tc.expected})
		if err != nil {
			t.Errorf("%s: err %v", tc.op, err)
			continue
		}
		if ok != tc.want {
			t.Errorf("%s %v %v: got %v want %v", tc.op, tc.value, tc.expected, ok, tc.want)
		}
	}
	if _, _, err := evaluateCondition(map[string]any{"value": "x", "operator": "gt", "expected": 1}); err == nil {
		t.Error("non-numeric actual should error")
	}
	if _, _, err := evaluateCondition(map[string]any{"value": 1, "operator": "gt", "expected": "y"}); err == nil {
		t.Error("non-numeric expected should error")
	}
	if _, _, err := evaluateCondition(map[string]any{"value": 1, "operator": "gt"}); err == nil {
		t.Error("gt without expected should error")
	}
}

func TestEvaluateConditionContains(t *testing.T) {
	ok, _, err := evaluateCondition(map[string]any{"value": "hello world", "operator": "contains", "expected": "world"})
	if err != nil || !ok {
		t.Errorf("contains string: ok=%v err=%v", ok, err)
	}
	ok, _, err = evaluateCondition(map[string]any{"value": []any{1.0, 2.0, 3.0}, "operator": "in", "expected": 2})
	if err != nil || !ok {
		t.Errorf("contains slice: ok=%v err=%v", ok, err)
	}
	ok, _, err = evaluateCondition(map[string]any{"value": 42, "operator": "contains", "expected": "4"})
	if err != nil || !ok {
		t.Errorf("contains fmt.Sprint fallback: ok=%v err=%v", ok, err)
	}
	ok, _, err = evaluateCondition(map[string]any{"value": "abc", "operator": "not_contains", "expected": "zzz"})
	if err != nil || !ok {
		t.Errorf("not_contains: ok=%v err=%v", ok, err)
	}
	ok, _, err = evaluateCondition(map[string]any{"value": nil, "operator": "contains", "expected": "x"})
	if err != nil || ok {
		t.Errorf("contains nil: ok=%v err=%v", ok, err)
	}
	if _, _, err := evaluateCondition(map[string]any{"value": "a", "operator": "contains"}); err == nil {
		t.Error("contains without expected should error")
	}
}

func TestEvaluateConditionOperatorAliasesAndUnknown(t *testing.T) {
	// op alias
	ok, _, err := evaluateCondition(map[string]any{"value": true, "op": "is_true"})
	if err != nil || !ok {
		t.Errorf("op alias is_true: ok=%v err=%v", ok, err)
	}
	// Blank operator falls back to truthy
	ok, _, err = evaluateCondition(map[string]any{"value": true, "operator": "   "})
	if err != nil || !ok {
		t.Errorf("blank operator: ok=%v err=%v", ok, err)
	}
	// Unknown operator
	if _, _, err := evaluateCondition(map[string]any{"value": 1, "operator": "bogus"}); err == nil {
		t.Error("unknown operator should error")
	}
}

func TestNormalizeConditionOperator(t *testing.T) {
	cases := map[string]string{
		"":              "truthy",
		"TRUE":          "truthy",
		"is_true":       "truthy",
		"False":         "falsy",
		"is_false":      "falsy",
		"=":             "eq",
		"==":            "eq",
		"equals":        "eq",
		"!=":            "ne",
		"<>":            "ne",
		"not_equals":    "ne",
		">":             "gt",
		">=":            "gte",
		"<":             "lt",
		"<=":            "lte",
		"contains":      "contains",
		"in":            "contains",
		"not_contains":  "not_contains",
		"not-contains":  "not_contains",
		"not in":        "not_contains",
		"not_in":        "not_contains",
		"  Weird  Op  ": "weird  op",
	}
	for in, want := range cases {
		if got := normalizeConditionOperator(in); got != want {
			t.Errorf("normalizeConditionOperator(%q) = %q, want %q", in, got, want)
		}
	}
}

func TestValuesEqual(t *testing.T) {
	if !valuesEqual(1.0, 1) {
		t.Error("numeric equality failed")
	}
	if !valuesEqual(true, "true") {
		t.Error("bool/string coercion failed")
	}
	if !valuesEqual("x", "x") {
		t.Error("string equality failed")
	}
	if valuesEqual("abc", 2) {
		t.Error("string vs number should differ")
	}
	if valuesEqual(1, 2) {
		t.Error("1 and 2 should differ")
	}
}

func TestCompareNumbersUnknownOperator(t *testing.T) {
	if _, err := compareNumbers(1, 2, "weird"); err == nil {
		t.Error("unknown numeric operator should error")
	}
}

func TestContainsValueSliceAndFallback(t *testing.T) {
	if containsValue(nil, "x") {
		t.Error("nil should not contain")
	}
	if !containsValue([]any{"a", "b"}, "b") {
		t.Error("slice should contain element")
	}
	if containsValue([]any{"a"}, "z") {
		t.Error("slice should not contain missing element")
	}
	if !containsValue("hello", "ell") {
		t.Error("string contains failed")
	}
	if !containsValue(12345, "234") {
		t.Error("fmt.Sprint fallback contains failed")
	}
}

func TestToBoolVariants(t *testing.T) {
	truthy := []any{true, "true", "1", "yes", "y", "on", "TRUE", " Yes ", 1.0, float32(2), 3, int64(4), json.Number("5")}
	for _, v := range truthy {
		if b, ok := toBool(v); !ok || !b {
			t.Errorf("toBool(%#v) = %v,%v want true", v, b, ok)
		}
	}
	falsy := []any{false, "false", "0", "no", "n", "off", "", 0.0, float32(0), 0, int64(0), json.Number("0")}
	for _, v := range falsy {
		if b, ok := toBool(v); !ok || b {
			t.Errorf("toBool(%#v) = %v,%v want false", v, b, ok)
		}
	}
	for _, v := range []any{nil, "bogus", struct{}{}, json.Number("abc")} {
		if _, ok := toBool(v); ok {
			t.Errorf("toBool(%#v) should not be compatible", v)
		}
	}
}

func TestToFloatVariants(t *testing.T) {
	valid := []struct {
		in   any
		want float64
	}{
		{1.5, 1.5},
		{float32(2.5), 2.5},
		{3, 3},
		{int64(4), 4},
		{json.Number("5.5"), 5.5},
	}
	for _, tc := range valid {
		got, ok := toFloat(tc.in)
		if !ok || got != tc.want {
			t.Errorf("toFloat(%#v) = %v,%v want %v", tc.in, got, ok, tc.want)
		}
	}
	for _, v := range []any{"5", nil, true} {
		if _, ok := toFloat(v); ok {
			t.Errorf("toFloat(%#v) should fail", v)
		}
	}
}

func TestNumberAsInt(t *testing.T) {
	if n, ok := numberAsInt(3.7); !ok || n != 3 {
		t.Errorf("float: got %d,%v", n, ok)
	}
	if n, ok := numberAsInt(" 42 "); !ok || n != 42 {
		t.Errorf("string: got %d,%v", n, ok)
	}
	if _, ok := numberAsInt("x"); ok {
		t.Error("non-numeric string should fail")
	}
	if _, ok := numberAsInt(nil); ok {
		t.Error("nil should fail")
	}
}

func TestResponseError(t *testing.T) {
	if got := responseError(map[string]any{"error": "boom"}); got != "boom" {
		t.Errorf("error field: %q", got)
	}
	if got := responseError(map[string]any{"message": "oops"}); got != "oops" {
		t.Errorf("message field: %q", got)
	}
	if got := responseError(map[string]any{}); got != "unknown error" {
		t.Errorf("fallback: %q", got)
	}
}

func TestScreenshotPayloadVariants(t *testing.T) {
	if _, err := screenshotPayload(nil); err == nil {
		t.Error("nil resp should error")
	}
	if _, err := screenshotPayload(map[string]any{"success": false, "error": "denied"}); err == nil {
		t.Error("top-level failure should error")
	}
	if _, err := screenshotPayload(map[string]any{"success": true}); err == nil {
		t.Error("missing image should error")
	}
	if _, err := screenshotPayload(map[string]any{
		"success": true,
		"data":    map[string]any{"success": false, "message": "agent failed"},
	}); err == nil {
		t.Error("data-level failure should error")
	}
	payload, err := screenshotPayload(map[string]any{
		"success": true,
		"width":   10,
		"data":    map[string]any{"image": "img", "extra": 1},
	})
	if err != nil {
		t.Fatalf("valid payload: %v", err)
	}
	if payload["image"] != "img" || payload["extra"] != 1 {
		t.Errorf("payload should merge data fields: %+v", payload)
	}
}

func TestScreenshotMessage(t *testing.T) {
	if got := screenshotMessage(map[string]any{"width": 640, "height": 480}); got != "screenshot captured: 640x480" {
		t.Errorf("dimensioned: %q", got)
	}
	if got := screenshotMessage(map[string]any{"width": "x"}); got != "screenshot captured" {
		t.Errorf("no dims: %q", got)
	}
}

// ---------- Engine helper: workflowToJSON ----------

func TestWorkflowToJSON(t *testing.T) {
	e, _, _ := newTestEngine(t)
	now := time.Now()
	wf := &models.Workflow{Name: "w", Description: "d", Status: "running", StartTime: &now}
	wf.SetSteps([]models.WorkflowStep{{ID: "s1", Script: "a.lua"}})
	ss := &models.StepStatus{StepID: "s1", Name: "step", Status: "completed", WorkerID: "a1"}

	j := e.workflowToJSON(wf, map[string]*models.StepStatus{"s1": ss})
	if j["name"] != "w" || j["status"] != "running" {
		t.Errorf("unexpected json: %+v", j)
	}
	steps, ok := j["steps"].([]any)
	if !ok || len(steps) != 1 {
		t.Fatalf("steps not serialized: %#v", j["steps"])
	}
	stepStatus, ok := j["stepStatus"].(map[string]any)
	if !ok {
		t.Fatalf("stepStatus missing: %#v", j["stepStatus"])
	}
	entry, ok := stepStatus["s1"].(map[string]any)
	if !ok || entry["workerId"] != "a1" {
		t.Errorf("unexpected stepStatus entry: %#v", entry)
	}
}

// ---------- Cancel / query API ----------

func TestCancelNotRunning(t *testing.T) {
	e, _, _ := newTestEngine(t)
	if err := e.Cancel(12345); err == nil {
		t.Fatal("cancelling unknown workflow should error")
	}
}

func TestCancelRunningWorkflow(t *testing.T) {
	e, reg, db := newTestEngine(t)
	registerAgent(reg, "a1", &mockConn{})

	wf := &models.Workflow{Name: "cancellable"}
	wf.SetSteps([]models.WorkflowStep{
		{ID: "wait", Type: "wait", TimeoutSeconds: 30},
		{ID: "after", Type: "wait", DependsOn: []string{"wait"}, TimeoutSeconds: 1},
	})
	if err := e.Submit(wf); err != nil {
		t.Fatalf("submit: %v", err)
	}

	// Wait until running
	waitFor(t, 2*time.Second, func() bool {
		_, ok := e.GetExecution(wf.ID)
		return ok
	}, "workflow should be running")

	if err := e.Cancel(wf.ID); err != nil {
		// Legitimate yield path after the runner finalized the row first: if the
		// runner's terminal write beat the cancel write, Cancel reports
		// "not running" — here we only require the row to have reached some
		// terminal state, not cancelled (the cancelled-only assertion below
		// covers the path where the cancel took effect).
		var probe models.Workflow
		db.First(&probe, wf.ID)
		if probe.Status != "completed" && probe.Status != "failed" && probe.Status != "cancelled" {
			t.Fatalf("cancel: %v (and row status %q is not a valid terminal state)", err, probe.Status)
		}
		return
	}

	if _, ok := e.GetExecution(wf.ID); ok {
		t.Error("execution should be removed after cancel")
	}

	var got models.Workflow
	db.First(&got, wf.ID)
	if got.Status != "cancelled" {
		t.Errorf("expected cancelled, got %s", got.Status)
	}
	if got.EndTime == nil {
		t.Error("end time should be set")
	}

	// Unexecuted pending steps should be marked skipped
	var skipped []models.StepStatus
	db.Where("workflow_id = ? AND status = ?", wf.ID, "skipped").Find(&skipped)
	if len(skipped) == 0 {
		t.Error("pending steps should be skipped after cancel")
	}
}

// TestCancelAfterStepStartedKeepsCancelledStatus pins down the terminal-state
// arbitration: when the cancel lands after the step already went running (the
// runner has passed the ctx check at the top of the loop and is parked in the
// in-step select), the runner exits the loop because the step returns a ctx
// error and writes a terminal state. After the first fix (adding only the write
// condition) -race -count=50 still failed 3/50: if Cancel called exec.cancel()
// before persisting, the awakened runner would race ahead and persist a
// mis-computed completed, and Cancel would end up yielding to the wrong
// terminal state and returning an error. Current semantics: Cancel must
// persist first and wake the runner second (the cancel always takes effect and
// always returns nil); the runner's write-back can only yield, so the row's
// terminal state stays cancelled. This test's sync point guarantees the cancel
// lands inside the in-step select — exactly the interleaving that reproduced
// completed overwriting cancelled 60/60 before the fix.
func TestCancelAfterStepStartedKeepsCancelledStatus(t *testing.T) {
	e, reg, db := newTestEngine(t)
	registerAgent(reg, "a1", &mockConn{})

	wf := &models.Workflow{Name: "cancel-after-step-started"}
	wf.SetSteps([]models.WorkflowStep{{ID: "wait", Type: "wait", TimeoutSeconds: 30}})
	if err := e.Submit(wf); err != nil {
		t.Fatalf("submit: %v", err)
	}

	// Sync point: wait for the step row to become running — by then the runner has
	// necessarily left the early-exit check at the top of the loop, and the cancel
	// can only travel the contested path "in-step select wakes -> loop exit ->
	// terminal write-back"
	waitFor(t, 2*time.Second, func() bool {
		var ss models.StepStatus
		db.Where("workflow_id = ? AND step_id = ?", wf.ID, "wait").First(&ss)
		return ss.Status == "running"
	}, "wait step should reach running")

	if err := e.Cancel(wf.ID); err != nil {
		t.Fatalf("cancel: %v", err)
	}
	// Wait for the runner to finish its terminal section (reading the DB after the
	// defer removed it from the running table must see the final value)
	waitFor(t, 2*time.Second, func() bool {
		_, ok := e.GetExecution(wf.ID)
		return !ok
	}, "execution should be removed")

	var got models.Workflow
	db.First(&got, wf.ID)
	if got.Status != "cancelled" {
		t.Errorf("expected cancelled, got %s", got.Status)
	}
	if got.EndTime == nil {
		t.Error("end time should be set")
	}
}

// TestExecuteFinalStatusHonoursCancelledContext pins down the runner-side
// terminal-status computation directly: without going through Cancel (bypassing
// the "cancel persists first" ordering guard), cancel the runner's ctx outright,
// reproducing the path "step marked cancelled because ctx ended ->
// anyStepStatus("failed") does not see it -> finalStatus mis-computed as
// completed". Terminal-status computation must treat a cancelled ctx as
// cancelled — otherwise, if the runner persists first in the write race, the
// DB ends up with a factually wrong completed; this also future-proofs any new
// cancel-ctx path (shutdown, timeout policy).
func TestExecuteFinalStatusHonoursCancelledContext(t *testing.T) {
	e, _, db := newTestEngine(t)

	wf := &models.Workflow{Name: "final-status-ctx-cancelled", Status: "running"}
	steps := []models.WorkflowStep{{ID: "wait", Type: "wait", TimeoutSeconds: 30}}
	wf.SetSteps(steps)
	if err := db.Create(wf).Error; err != nil {
		t.Fatal(err)
	}
	// Same as Submit: the StepStatus must go into StepState AND be persisted —
	// the sync point below polls the step_statuses table row; a memory-only entry
	// has no row and updateStepStatusRow would update 0 rows.
	ssRow := &models.StepStatus{WorkflowID: wf.ID, StepID: "wait", Status: "pending"}
	if err := db.Create(ssRow).Error; err != nil {
		t.Fatal(err)
	}
	stepState := map[string]*models.StepStatus{
		"wait": ssRow,
	}
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	exec := &Execution{Workflow: wf, Steps: steps, StepState: stepState, cancel: cancel}

	done := make(chan struct{})
	go func() {
		defer close(done)
		e.execute(ctx, exec)
	}()

	// Sync to the step row being running: the runner is parked in the wait step's
	// select, so cancelling the ctx now must travel the "step cancelled -> loop
	// exit -> terminal write-back" path rather than the top-of-loop early exit.
	waitFor(t, 2*time.Second, func() bool {
		var ss models.StepStatus
		db.Where("workflow_id = ? AND step_id = ?", wf.ID, "wait").First(&ss)
		return ss.Status == "running"
	}, "wait step should reach running")

	cancel()
	<-done

	var got models.Workflow
	db.First(&got, wf.ID)
	if got.Status != "cancelled" {
		t.Errorf("runner terminal status should honour cancelled ctx, got %s", got.Status)
	}
}

// TestTerminalWriteYieldsWhenRowNotRunning pins down the write condition itself
// (no scheduling race involved): when the row is already terminal (simulating
// Cancel persisting first here), execute's terminal write-back must yield —
// not overwrite cancelled, and not re-emit the completed broadcast.
func TestTerminalWriteYieldsWhenRowNotRunning(t *testing.T) {
	e, _, db := newTestEngine(t)

	wf := &models.Workflow{Name: "yield-on-terminal", Status: "cancelled"}
	wf.SetSteps([]models.WorkflowStep{{ID: "w", Type: "wait", TimeoutSeconds: 1}})
	if err := db.Create(wf).Error; err != nil {
		t.Fatal(err)
	}
	stepState := map[string]*models.StepStatus{
		"w": {WorkflowID: wf.ID, StepID: "w", Status: "pending"},
	}
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	e.execute(ctx, &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: stepState, cancel: cancel})

	var got models.Workflow
	db.First(&got, wf.ID)
	if got.Status != "cancelled" {
		t.Errorf("terminal write should yield to existing terminal status, got %s", got.Status)
	}
}

// TestCancelYieldsWhenWorkflowAlreadyTerminal is the Cancel-side symmetric
// yield: in the narrow window between checking the running table and persisting,
// if execute already wrote a terminal state, the cancel must not rewrite a
// completed workflow into cancelled, nor mark pending steps skipped; it returns
// an error matching the existing "not running" contract.
func TestCancelYieldsWhenWorkflowAlreadyTerminal(t *testing.T) {
	e, _, db := newTestEngine(t)

	wf := &models.Workflow{Name: "cancel-after-terminal", Status: "completed"}
	if err := db.Create(wf).Error; err != nil {
		t.Fatal(err)
	}
	db.Create(&models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"})
	// Only the cancel function is needed here: the Execution manually hung in the
	// running table requires it; the ctx itself is unused (this test does not run execute)
	_, cancel := context.WithCancel(context.Background())
	defer cancel()

	// Manually hang the execution back in the running table, replicating the narrow
	// window where "the defer removal happens after the terminal write-back"
	e.mu.Lock()
	e.running[wf.ID] = &Execution{Workflow: wf, Steps: wf.GetSteps(),
		StepState: map[string]*models.StepStatus{}, cancel: cancel}
	e.mu.Unlock()

	if err := e.Cancel(wf.ID); err == nil {
		t.Error("cancelling an already-terminal workflow should error like not-running")
	}

	var got models.Workflow
	db.First(&got, wf.ID)
	if got.Status != "completed" {
		t.Errorf("cancel should not overwrite terminal status, got %s", got.Status)
	}
	var skipped int64
	db.Model(&models.StepStatus{}).Where("workflow_id = ? AND status = ?", wf.ID, "skipped").Count(&skipped)
	if skipped != 0 {
		t.Errorf("cancel that yielded should not skip steps, got %d skipped", skipped)
	}
}

func TestListAndGetWorkflow(t *testing.T) {
	e, _, db := newTestEngine(t)
	wf := &models.Workflow{Name: "lw"}
	wf.SetSteps([]models.WorkflowStep{{ID: "s1", Script: "a.lua"}})
	if err := db.Create(wf).Error; err != nil {
		t.Fatal(err)
	}
	db.Create(&models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "completed"})

	list, err := e.ListWorkflows()
	if err != nil || len(list) != 1 {
		t.Fatalf("list: %v count=%d", err, len(list))
	}

	got, steps, err := e.GetWorkflow(wf.ID)
	if err != nil || got.ID != wf.ID || len(steps) != 1 {
		t.Fatalf("get: %v %+v %+v", err, got, steps)
	}

	if _, _, err := e.GetWorkflow(99999); err == nil {
		t.Error("unknown workflow should error")
	}
}

// ---------- runScriptOnce failure variants ----------

func TestRunScriptOnceResponseFailures(t *testing.T) {
	e, reg, _ := newTestEngine(t)
	writeScript(t, e, "a.lua")
	step := models.WorkflowStep{ID: "s", Script: "a.lua"}
	step.Script, _ = e.store.Resolve(step.Script) // simulate validateSteps having resolved the absolute path

	conn := &mockConn{responses: []map[string]any{{"success": false, "message": "agent says no"}}}
	registerAgent(reg, "a1", conn)
	if err := e.runScriptOnce(context.Background(), conn, step, time.Second); err == nil {
		t.Error("success=false with message should error")
	}

	conn2 := &mockConn{responses: []map[string]any{{"success": false}}}
	registerAgent(reg, "a2", conn2)
	if err := e.runScriptOnce(context.Background(), conn2, step, time.Second); err == nil {
		t.Error("success=false without message should error")
	}

	connErr := &mockConn{errs: []error{errors.New("transport down")}}
	registerAgent(reg, "a3", connErr)
	if err := e.runScriptOnce(context.Background(), connErr, step, time.Second); err == nil {
		t.Error("command error should propagate")
	}
}

func TestRunScriptOnceTimesOut(t *testing.T) {
	e, reg, _ := newTestEngine(t)
	writeScript(t, e, "a.lua")
	conn := &mockConn{delay: 2 * time.Second}
	registerAgent(reg, "a1", conn)
	step := models.WorkflowStep{ID: "s", Script: "a.lua"}
	step.Script, _ = e.store.Resolve(step.Script)
	start := time.Now()
	err := e.runScriptOnce(context.Background(), conn, step, 200*time.Millisecond)
	if err == nil {
		t.Fatal("expected timeout error")
	}
	if time.Since(start) > time.Second {
		t.Error("timeout should not wait for slow agent")
	}
}

// TestRunScriptOnceSendsInlineContent: the inline dispatch must carry
// content/language (same as the handlers' single/batch send, per
// docs/android-agent-design.md §3.2).
func TestRunScriptOnceSendsInlineContent(t *testing.T) {
	e, reg, _ := newTestEngine(t)
	writeScript(t, e, "a.lua")
	conn := &mockConn{responses: []map[string]any{{"success": true}}}
	registerAgent(reg, "a1", conn)

	step := models.WorkflowStep{ID: "s", Script: "a.lua"}
	step.Script, _ = e.store.Resolve(step.Script)
	if err := e.runScriptOnce(context.Background(), conn, step, 2*time.Second); err != nil {
		t.Fatalf("run: %v", err)
	}
	conn.mu.Lock()
	data := conn.lastData
	conn.mu.Unlock()
	if data["path"] == "" || !strings.HasSuffix(data["path"].(string), "a.lua") {
		t.Errorf("path should be resolved absolute path, got %v", data["path"])
	}
	if data["content"] != "print('a.lua')" {
		t.Errorf("content should be inlined file body, got %v", data["content"])
	}
	// Script versioning (issue 146): the payload carries a content fingerprint,
	// aligned with the handlers' single/batch send
	if data["contentSha256"] != scripts.Sha256Of([]byte("print('a.lua')")) {
		t.Errorf("contentSha256 mismatch, got %v", data["contentSha256"])
	}
	if data["language"] != "lua" {
		t.Errorf("language should be inferred lua, got %v", data["language"])
	}
	if ms, ok := data["timeout"].(int); !ok || ms != 2000 {
		t.Errorf("timeout should be 2000ms, got %v", data["timeout"])
	}
}

// TestRunScriptOnceMissingScriptFails: when the server cannot read the script
// the step fails directly (the desktop deployment contract is a shared
// filesystem — if the server cannot read it the agent cannot either, so
// failing early is clearer).
func TestRunScriptOnceMissingScriptFails(t *testing.T) {
	e, reg, _ := newTestEngine(t)
	conn := &mockConn{}
	registerAgent(reg, "a1", conn)

	step := models.WorkflowStep{ID: "s", Script: "gone.lua"}
	step.Script, _ = e.store.Resolve(step.Script)
	err := e.runScriptOnce(context.Background(), conn, step, time.Second)
	if err == nil {
		t.Fatal("missing script should fail the step")
	}
	if !strings.Contains(err.Error(), "step s") {
		t.Errorf("error should carry step ID, got %v", err)
	}
	if conn.callCount() != 0 {
		t.Errorf("missing script should not reach agent, got %d calls", conn.callCount())
	}
}

// ---------- executeStep: timeout and cancellation during retries ----------

func TestExecuteStepScriptTimesOut(t *testing.T) {
	e, reg, db := newTestEngine(t)
	conn := &mockConn{delay: 2 * time.Second}
	registerAgent(reg, "a1", conn)

	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{ID: "s1", Script: "a.lua", TimeoutSeconds: 1}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	if err := e.executeStep(context.Background(), exec, exec.Steps[0]); err == nil {
		t.Fatal("expected timeout failure")
	}
	if ss.Status != "failed" {
		t.Errorf("expected failed, got %s", ss.Status)
	}
}

func TestExecuteStepCancelledDuringBackoff(t *testing.T) {
	e, reg, db := newTestEngine(t)
	conn := &mockConn{responses: []map[string]any{{"success": false, "message": "flaky"}}}
	registerAgent(reg, "a1", conn)

	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{
		ID: "s1", Script: "a.lua", TimeoutSeconds: 5,
		MaxRetries: 3, RetryBackoffSeconds: 30,
	}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	ctx, cancel := context.WithCancel(context.Background())
	go func() {
		time.Sleep(200 * time.Millisecond)
		cancel()
	}()
	if err := e.executeStep(ctx, exec, exec.Steps[0]); err == nil {
		t.Fatal("expected cancellation")
	}
	if ss.Status != "cancelled" {
		t.Errorf("expected cancelled during backoff, got %s", ss.Status)
	}
}

// ---------- Failed dependency -> downstream skipped ----------

func TestFindReadyStepsSkipsDownstreamOfFailed(t *testing.T) {
	e, _, db := newTestEngine(t)
	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{
		{ID: "a", Script: "a.lua"},
		{ID: "b", Script: "b.lua", DependsOn: []string{"a"}},
		{ID: "c", Script: "c.lua"},
	})
	db.Create(wf)
	ssA := &models.StepStatus{WorkflowID: wf.ID, StepID: "a", Status: "failed"}
	db.Create(ssA)
	ssB := &models.StepStatus{WorkflowID: wf.ID, StepID: "b", Status: "pending"}
	db.Create(ssB)
	ssC := &models.StepStatus{WorkflowID: wf.ID, StepID: "c", Status: "pending"}
	db.Create(ssC)
	exec := &Execution{
		Workflow:  wf,
		Steps:     wf.GetSteps(),
		StepState: map[string]*models.StepStatus{"a": ssA, "b": ssB, "c": ssC},
	}

	// a is done but failed: b should be marked skipped, c ready
	ready := e.findReadySteps(exec, map[string]bool{"a": true})
	if len(ready) != 1 || ready[0].ID != "c" {
		t.Fatalf("expected only c ready, got %+v", ready)
	}
	if ssB.Status != "skipped" {
		t.Errorf("downstream of failed dep should be skipped, got %s", ssB.Status)
	}

	var stored models.StepStatus
	db.Where("workflow_id = ? AND step_id = ?", wf.ID, "b").First(&stored)
	if stored.Status != "skipped" {
		t.Errorf("skip should be persisted, got %s", stored.Status)
	}

	// a not counted as completed: a is skipped due to its failed state, b is not
	// ready because its dependency is unfinished
	ssB.Status = "pending"
	ready = e.findReadySteps(exec, map[string]bool{})
	if len(ready) != 1 || ready[0].ID != "c" {
		t.Fatalf("expected only c ready when failed dep uncompleted, got %+v", ready)
	}
}

func TestExecuteWaitsAndExitsWhenNoReadySteps(t *testing.T) {
	e, _, db := newTestEngine(t)
	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{
		{ID: "b", Script: "b.lua", DependsOn: []string{"ghost"}},
		{ID: "dead", Script: "d.lua"},
	})
	db.Create(wf)
	ssB := &models.StepStatus{WorkflowID: wf.ID, StepID: "b", Status: "pending"}
	db.Create(ssB)
	ssDead := &models.StepStatus{WorkflowID: wf.ID, StepID: "dead", Status: "failed"}
	db.Create(ssDead)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"b": ssB, "dead": ssDead}}

	// The ghost dependency never completes: execute takes the "wait and re-check"
	// path; exit via a timing-out ctx
	ctx, cancel := context.WithTimeout(context.Background(), 700*time.Millisecond)
	defer cancel()
	done := make(chan struct{})
	go func() {
		e.execute(ctx, exec)
		close(done)
	}()
	select {
	case <-done:
	case <-time.After(5 * time.Second):
		t.Fatal("execute did not exit on ctx cancellation")
	}

	// A ctx cancellation is an early return: no final status written, step stays pending
	if ssB.Status != "pending" {
		t.Errorf("step should remain pending, got %s", ssB.Status)
	}
	var got models.Workflow
	db.First(&got, wf.ID)
	if got.Status != "running" {
		t.Errorf("workflow should not be finalized on ctx exit, got %s", got.Status)
	}
}

func TestSubmitDependencyFailureWorkflowFails(t *testing.T) {
	e, reg, db := newTestEngine(t)
	registerAgent(reg, "a1", &mockConn{responses: []map[string]any{{"success": false, "message": "boom"}}})

	wf := &models.Workflow{Name: "dep-fail"}
	wf.SetSteps([]models.WorkflowStep{
		{ID: "bad", Script: "a.lua", TimeoutSeconds: 5},
		{ID: "independent", Type: "wait", TimeoutSeconds: 1},
	})
	if err := e.Submit(wf); err != nil {
		t.Fatalf("submit: %v", err)
	}

	deadline := time.Now().Add(5 * time.Second)
	var status string
	for time.Now().Before(deadline) {
		var got models.Workflow
		db.First(&got, wf.ID)
		status = got.Status
		if status == "failed" {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	if status != "failed" {
		t.Fatalf("expected failed, got %s", status)
	}
}

// ---------- validateConditionStep direct unit tests ----------

func TestValidateConditionStepVariants(t *testing.T) {
	if err := validateConditionStep(models.WorkflowStep{ID: "s", Type: "condition"}); err == nil {
		t.Error("empty parameters should be rejected")
	}
	if err := validateConditionStep(models.WorkflowStep{
		ID: "s", Type: "condition", Parameters: map[string]any{"expression": true},
	}); err != nil {
		t.Errorf("expression parameter should be accepted: %v", err)
	}
	if err := validateConditionStep(models.WorkflowStep{
		ID: "s", Type: "condition", Parameters: map[string]any{"actual": 1, "operator": "gt", "expected": 0},
	}); err != nil {
		t.Errorf("actual parameter should be accepted: %v", err)
	}
	if err := validateConditionStep(models.WorkflowStep{
		ID: "s", Type: "condition", Parameters: map[string]any{"operator": "gt"},
	}); err == nil {
		t.Error("parameters without value/expression should be rejected")
	}
}

// ---------- executeStep edge cases ----------

func TestExecuteStepMissingStepState(t *testing.T) {
	e, reg, db := newTestEngine(t)
	registerAgent(reg, "a1", &mockConn{})

	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{ID: "ghost", Script: "a.lua"}})
	db.Create(wf)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{}}

	if err := e.executeStep(context.Background(), exec, exec.Steps[0]); err == nil {
		t.Fatal("missing step state should error")
	}
}

func TestExecuteStepDefaultTimeoutAndClampedRetries(t *testing.T) {
	e, reg, db := newTestEngine(t)
	writeScript(t, e, "a.lua")
	conn := &mockConn{responses: []map[string]any{{"success": true}}}
	registerAgent(reg, "a1", conn)

	// No TimeoutSeconds -> default timeout; negative MaxRetries -> at least 1 attempt
	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{ID: "s1", Script: "a.lua", MaxRetries: -2}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}
	exec.Steps[0].Script, _ = e.store.Resolve(exec.Steps[0].Script)

	if err := e.executeStep(context.Background(), exec, exec.Steps[0]); err != nil {
		t.Fatalf("default timeout path should succeed: %v", err)
	}
	if ss.Status != "completed" {
		t.Errorf("expected completed, got %s", ss.Status)
	}
}

func TestExecuteStepPreCancelledContext(t *testing.T) {
	e, reg, db := newTestEngine(t)
	registerAgent(reg, "a1", &mockConn{})

	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{ID: "s1", Script: "a.lua", TimeoutSeconds: 5}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	ctx, cancel := context.WithCancel(context.Background())
	cancel()
	if err := e.executeStep(ctx, exec, exec.Steps[0]); err == nil {
		t.Fatal("pre-cancelled context should error")
	}
	if ss.Status != "cancelled" {
		t.Errorf("expected cancelled, got %s", ss.Status)
	}
}

// ---------- screenshot: no agent and timeout ----------

func TestExecuteScreenshotStepNoAgent(t *testing.T) {
	e, _, db := newTestEngine(t)
	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{ID: "s1", Type: "screenshot", TimeoutSeconds: 5}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	if err := e.executeScreenshotStep(context.Background(), exec, exec.Steps[0], ss); err == nil {
		t.Fatal("no agent should fail screenshot step")
	}
	if ss.Status != "failed" {
		t.Errorf("expected failed, got %s", ss.Status)
	}
}

func TestExecuteScreenshotStepTimesOut(t *testing.T) {
	e, reg, db := newTestEngine(t)
	registerAgent(reg, "a1", &mockConn{delay: 3 * time.Second})

	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{ID: "s1", Type: "screenshot", TimeoutSeconds: 1}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	if err := e.executeScreenshotStep(context.Background(), exec, exec.Steps[0], ss); err == nil {
		t.Fatal("expected timeout failure")
	}
	if ss.Status != "failed" {
		t.Errorf("expected failed, got %s", ss.Status)
	}
}

// ---------- Submit validation errors ----------

func TestSubmitRejectsEmptySteps(t *testing.T) {
	e, _, _ := newTestEngine(t)
	wf := &models.Workflow{Name: "empty"}
	if err := e.Submit(wf); err == nil {
		t.Fatal("empty workflow should be rejected")
	}
}

func TestSubmitRejectsInvalidScriptPath(t *testing.T) {
	e, _, _ := newTestEngine(t)
	wf := &models.Workflow{Name: "bad-script"}
	wf.SetSteps([]models.WorkflowStep{{ID: "s", Script: "not-lua.txt"}})
	err := e.Submit(wf)
	if err == nil {
		t.Fatal("invalid script should be rejected")
	}
	if !containsStr(err.Error(), "invalid workflow steps") {
		t.Errorf("error should wrap validation: %v", err)
	}
}

// ---------- wait / condition subdivisions ----------

func TestExecuteWaitStepUsesParametersSeconds(t *testing.T) {
	e, _, db := newTestEngine(t)
	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{
		ID: "s1", Type: "wait",
		Parameters: map[string]any{"seconds": 1},
	}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	if err := e.executeStep(context.Background(), exec, exec.Steps[0]); err != nil {
		t.Fatalf("wait with parameters.seconds: %v", err)
	}
	if ss.Status != "completed" {
		t.Errorf("expected completed, got %s", ss.Status)
	}
}

func TestExecuteWaitStepDefaultsToOneSecond(t *testing.T) {
	e, _, db := newTestEngine(t)
	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{ID: "s1", Type: "wait"}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	start := time.Now()
	if err := e.executeStep(context.Background(), exec, exec.Steps[0]); err != nil {
		t.Fatalf("default wait: %v", err)
	}
	if elapsed := time.Since(start); elapsed < 900*time.Millisecond {
		t.Errorf("default wait should sleep ~1s, elapsed %v", elapsed)
	}
}

func TestExecuteWaitStepIgnoresNonPositiveSeconds(t *testing.T) {
	e, _, db := newTestEngine(t)
	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{
		ID: "s1", Type: "wait", TimeoutSeconds: -5,
		Parameters: map[string]any{"seconds": -3},
	}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	start := time.Now()
	if err := e.executeStep(context.Background(), exec, exec.Steps[0]); err != nil {
		t.Fatalf("negative wait: %v", err)
	}
	if elapsed := time.Since(start); elapsed < 900*time.Millisecond {
		t.Errorf("negative seconds should fall back to 1s, elapsed %v", elapsed)
	}
}

func TestExecuteConditionStepPreCancelled(t *testing.T) {
	e, _, db := newTestEngine(t)
	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{ID: "s1", Type: "condition", Parameters: map[string]any{"value": true}}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	ctx, cancel := context.WithCancel(context.Background())
	cancel()
	if err := e.executeConditionStep(ctx, exec, exec.Steps[0], ss); err == nil {
		t.Fatal("pre-cancelled ctx should error")
	}
	if ss.Status != "cancelled" {
		t.Errorf("expected cancelled, got %s", ss.Status)
	}
}

func TestExecuteConditionStepInvalidExpressionFails(t *testing.T) {
	e, _, db := newTestEngine(t)
	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{
		ID: "s1", Type: "condition",
		Parameters: map[string]any{"expression": "not-a-bool"},
	}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	if err := e.executeStep(context.Background(), exec, exec.Steps[0]); err == nil {
		t.Fatal("invalid expression should fail the step")
	}
	if ss.Status != "failed" {
		t.Errorf("expected failed, got %s", ss.Status)
	}
}

func TestExecuteConditionStepCustomMessage(t *testing.T) {
	e, _, db := newTestEngine(t)
	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{
		ID: "s1", Type: "condition",
		Parameters: map[string]any{"value": false, "operator": "falsy"},
	}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	if err := e.executeConditionStep(context.Background(), exec, exec.Steps[0], ss); err != nil {
		t.Fatalf("falsy of false should pass: %v", err)
	}
	if ss.Status != "completed" || ss.Message == "" {
		t.Errorf("expected completed with message, got %s %q", ss.Status, ss.Message)
	}
}

// ---------- screenshot step failure variants ----------

func TestExecuteScreenshotStepCancelled(t *testing.T) {
	e, reg, db := newTestEngine(t)
	registerAgent(reg, "a1", &mockConn{delay: 5 * time.Second})

	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{ID: "s1", Type: "screenshot", TimeoutSeconds: 5}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	ctx, cancel := context.WithCancel(context.Background())
	go func() {
		time.Sleep(150 * time.Millisecond)
		cancel()
	}()
	if err := e.executeScreenshotStep(ctx, exec, exec.Steps[0], ss); err == nil {
		t.Fatal("expected cancellation")
	}
	if ss.Status != "cancelled" {
		t.Errorf("expected cancelled, got %s", ss.Status)
	}
}

func TestExecuteScreenshotStepCommandError(t *testing.T) {
	e, reg, db := newTestEngine(t)
	registerAgent(reg, "a1", &mockConn{errs: []error{errors.New("conn broken")}})

	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{ID: "s1", Type: "screenshot", TimeoutSeconds: 5}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	if err := e.executeScreenshotStep(context.Background(), exec, exec.Steps[0], ss); err == nil {
		t.Fatal("expected command error")
	}
	if ss.Status != "failed" {
		t.Errorf("expected failed, got %s", ss.Status)
	}
}

func TestExecuteScreenshotStepNilResponse(t *testing.T) {
	e, reg, db := newTestEngine(t)
	registerAgent(reg, "a1", &mockConn{responses: []map[string]any{nil}})

	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{ID: "s1", Type: "screenshot", TimeoutSeconds: 5}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	if err := e.executeScreenshotStep(context.Background(), exec, exec.Steps[0], ss); err == nil {
		t.Fatal("nil response should fail")
	}
}

func TestExecuteScreenshotStepUsesDefaultTimeout(t *testing.T) {
	e, reg, db := newTestEngine(t)
	// TimeoutSeconds unset -> default 30s; the agent returns successfully here
	registerAgent(reg, "a1", &mockConn{responses: []map[string]any{{
		"success": true,
		"data":    map[string]any{"image": "img"},
	}}})

	wf := &models.Workflow{Name: "w", Status: "running"}
	wf.SetSteps([]models.WorkflowStep{{ID: "s1", Type: "screenshot"}})
	db.Create(wf)
	ss := &models.StepStatus{WorkflowID: wf.ID, StepID: "s1", Status: "pending"}
	db.Create(ss)
	exec := &Execution{Workflow: wf, Steps: wf.GetSteps(), StepState: map[string]*models.StepStatus{"s1": ss}}

	if err := e.executeScreenshotStep(context.Background(), exec, exec.Steps[0], ss); err != nil {
		t.Fatalf("default timeout path: %v", err)
	}
	if ss.Status != "completed" || ss.Message != "screenshot captured" {
		t.Errorf("unexpected status/message: %s %q", ss.Status, ss.Message)
	}
}

// ---------- Concurrent submission (covering execute's concurrent batches) ----------

func TestSubmitParallelStepsDistribute(t *testing.T) {
	e, reg, _ := newTestEngine(t)
	writeScript(t, e, "a.lua", "b.lua", "c.lua", "d.lua")
	registerAgent(reg, "a1", &mockConn{responses: []map[string]any{{"success": true}}})
	registerAgent(reg, "a2", &mockConn{responses: []map[string]any{{"success": true}}})

	wf := &models.Workflow{Name: "parallel"}
	wf.SetSteps([]models.WorkflowStep{
		{ID: "p1", Script: "a.lua", TimeoutSeconds: 5},
		{ID: "p2", Script: "b.lua", TimeoutSeconds: 5},
		{ID: "p3", Script: "c.lua", TimeoutSeconds: 5},
		{ID: "final", Script: "d.lua", DependsOn: []string{"p1", "p2", "p3"}, TimeoutSeconds: 5},
	})
	if err := e.Submit(wf); err != nil {
		t.Fatalf("submit: %v", err)
	}

	deadline := time.Now().Add(5 * time.Second)
	var status string
	for time.Now().Before(deadline) {
		var got models.Workflow
		e.db.First(&got, wf.ID)
		status = got.Status
		if status == "completed" || status == "failed" {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	if status != "completed" {
		t.Fatalf("expected completed, got %s", status)
	}
}

// ---------- Helpers ----------

func containsStr(s, sub string) bool {
	return strings.Contains(s, sub)
}

func waitFor(t *testing.T, timeout time.Duration, fn func() bool, message string) {
	t.Helper()
	deadline := time.Now().Add(timeout)
	for time.Now().Before(deadline) {
		if fn() {
			return
		}
		time.Sleep(10 * time.Millisecond)
	}
	t.Fatal(message)
}
