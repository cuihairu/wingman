package workflow

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"maps"
	"strconv"
	"strings"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/scripts"
)

// executeStep executes a single step
func (e *Engine) executeStep(ctx context.Context, exec *Execution, step models.WorkflowStep) error {
	ss := exec.stepStateRef(step.ID)
	if ss == nil {
		return fmt.Errorf("step state not found: %s", step.ID)
	}

	// mark as running
	now := time.Now()
	e.updateStepStatusRow(exec.Workflow.ID, step.ID, map[string]any{"status": "running", "start_time": now})
	startTime := now
	exec.setStepState(step.ID, func(s *models.StepStatus) {
		s.Status = "running"
		s.StartTime = &startTime
	})

	e.broadcastStepProgress(exec.Workflow.ID, step.ID, "running", "")

	// dispatch by step type
	stepType := step.Type
	if stepType == "" {
		stepType = "script"
	}
	if stepType == "wait" {
		return e.executeWaitStep(ctx, exec, step, ss)
	}
	if stepType == "condition" {
		return e.executeConditionStep(ctx, exec, step, ss)
	}
	if stepType == "screenshot" {
		return e.executeScreenshotStep(ctx, exec, step, ss)
	}

	// script step: select a worker (filter by requires first, then load-balance)
	conn, workerID, err := e.selectAgent(step.Workers, step.Requires)
	if err != nil {
		return e.failStep(ss, exec, step, err.Error())
	}
	e.reserveAgent(workerID)
	defer e.releaseAgent(workerID)

	// timeout
	timeout := time.Duration(step.TimeoutSeconds) * time.Second
	if timeout == 0 {
		timeout = 5 * time.Minute
	}

	// retry policy
	maxAttempts := step.MaxRetries + 1
	if maxAttempts < 1 {
		maxAttempts = 1
	}
	backoff := time.Duration(step.RetryBackoffSeconds) * time.Second
	if backoff <= 0 {
		backoff = 2 * time.Second
	}

	var lastErr error
	for attempt := 1; attempt <= maxAttempts; attempt++ {
		// if canceled before starting a new attempt, mark cancelled and return (distinct from failure)
		if err := ctx.Err(); err != nil {
			e.updateStepStatusRow(exec.Workflow.ID, step.ID, map[string]any{"status": "cancelled"})
			exec.setStepState(step.ID, func(s *models.StepStatus) {
				s.Status = "cancelled"
			})
			return err
		}

		// Execution record (ADR: Execution as the Platform Core Object): each
		// dispatch round corresponds to one execution, mounted with
		// WorkflowID/StepID (StepStatus is the pre-existing parallel record, kept
		// until the two converge); the terminal status is driven by that round's
		// runScriptOnce result.
		now := time.Now()
		stepExec := &models.Execution{
			ExecutionID: newExecutionID(),
			WorkflowID:  exec.Workflow.ID,
			StepID:      step.ID,
			AgentID:     workerID,
			ScriptPath:  step.Script,
			Status:      models.ExecutionRunning,
			StartedAt:   &now,
			TimeoutSec:  int(timeout.Seconds()),
			Artifacts:   "[]",
		}
		if err := e.db.Create(stepExec).Error; err != nil {
			log.Printf("[WorkflowEngine] Step %s: failed to persist execution record: %v", step.ID, err)
		}

		runErr := e.runScriptOnce(ctx, conn, step, timeout)
		// commit this round's execution terminal status: success / cancel / timeout (private sentinel) / other failures
		switch {
		case runErr == nil:
			e.finishStepExecution(stepExec.ID, models.ExecutionSucceeded, "")
		case ctx.Err() != nil:
			e.finishStepExecution(stepExec.ID, models.ExecutionCancelled, "")
		case errors.Is(runErr, errStepTimeout):
			e.finishStepExecution(stepExec.ID, models.ExecutionTimeout, runErr.Error())
		default:
			e.finishStepExecution(stepExec.ID, models.ExecutionFailed, runErr.Error())
		}

		if runErr == nil {
			lastErr = nil
			break
		}
		lastErr = runErr

		// canceled during execution: no retry, mark cancelled
		if ctx.Err() != nil {
			e.updateStepStatusRow(exec.Workflow.ID, step.ID, map[string]any{"status": "cancelled"})
			exec.setStepState(step.ID, func(s *models.StepStatus) {
				s.Status = "cancelled"
			})
			return ctx.Err()
		}

		// retry on timeout or script failure
		if attempt < maxAttempts {
			msg := fmt.Sprintf("attempt %d/%d failed: %s; retrying", attempt, maxAttempts, runErr.Error())
			e.updateStepStatusRow(exec.Workflow.ID, step.ID, map[string]any{"message": msg})
			exec.setStepState(step.ID, func(s *models.StepStatus) {
				s.Message = msg
			})
			e.broadcastStepProgress(exec.Workflow.ID, step.ID, "retry", msg)
			log.Printf("[WorkflowEngine] Step %s %s", step.ID, msg)

			select {
			case <-ctx.Done():
				e.updateStepStatusRow(exec.Workflow.ID, step.ID, map[string]any{"status": "cancelled"})
				exec.setStepState(step.ID, func(s *models.StepStatus) {
					s.Status = "cancelled"
				})
				return ctx.Err()
			case <-time.After(backoff):
			}
			backoff *= 2 // exponential backoff
		}
	}

	if lastErr != nil {
		return e.failStep(ss, exec, step, lastErr.Error())
	}

	// mark as completed
	endTime := time.Now()
	e.updateStepStatusRow(exec.Workflow.ID, step.ID, map[string]any{"status": "completed", "end_time": endTime, "worker_id": workerID})
	completedAt := endTime
	exec.setStepState(step.ID, func(s *models.StepStatus) {
		s.Status = "completed"
		s.WorkerID = workerID
		s.EndTime = &completedAt
	})

	e.broadcastStepProgress(exec.Workflow.ID, step.ID, "completed", "")
	return nil
}

// stepStateRef returns a pointer reference to a step's status (only for existence checks
// inside that step's execution goroutine; concurrent reads/writes of status fields must use
// setStepState / stepSnapshot).
func (exec *Execution) stepStateRef(stepID string) *models.StepStatus {
	exec.mu.RLock()
	defer exec.mu.RUnlock()
	return exec.StepState[stepID]
}

// updateStepStatusRow updates the step status row conditioned on workflow/step, avoiding GORM
// reflecting over a struct mutated concurrently.
func (e *Engine) updateStepStatusRow(workflowID uint, stepID string, updates map[string]any) {
	e.db.Model(&models.StepStatus{}).
		Where("workflow_id = ? AND step_id = ?", workflowID, stepID).
		Updates(updates)
}

func validateConditionStep(step models.WorkflowStep) error {
	if len(step.Parameters) == 0 {
		return fmt.Errorf("step %s: condition step requires parameters", step.ID)
	}
	if _, ok := step.Parameters["expression"]; ok {
		return nil
	}
	if _, ok := step.Parameters["value"]; ok {
		return nil
	}
	if _, ok := step.Parameters["actual"]; ok {
		return nil
	}
	return fmt.Errorf("step %s: condition step requires parameters.value (or actual/expression)", step.ID)
}

// errStepTimeout is the script-dispatch timeout sentinel: the select timeout branch in
// runScriptOnce wraps it, and the step execution layer uses errors.Is to distinguish the
// Execution terminal status timeout from an ordinary failed.
var errStepTimeout = errors.New("script dispatch timed out")

// runScriptOnce dispatches one script execution to the agent, honoring the step timeout and workflow cancellation.
func (e *Engine) runScriptOnce(ctx context.Context, conn agent.AgentConn, step models.WorkflowStep, timeout time.Duration) error {
	// Inline content: consistent with handlers single/batch dispatch (docs/android-agent-design.md §3.2);
	// agents without a server filesystem, such as Android, depend on the content field; the desktop
	// runtime ignores content and keeps using path. step.Script was resolved to an absolute path in
	// validateSteps; the established deployment contract for desktop workflows is that the server and
	// the agent share a filesystem, so a read failure fails the step directly (the runtime could not
	// read it either at that point; failing earlier just gives a clearer message).
	content, err := scripts.ReadInline(step.Script)
	if err != nil {
		return fmt.Errorf("step %s: %w", step.ID, err)
	}

	done := make(chan error, 1)
	go func() {
		data := map[string]any{
			"path":          step.Script,
			"content":       string(content),
			"contentSha256": scripts.Sha256Of(content),
			"timeout":       int(timeout.Milliseconds()),
		}
		if lang := scripts.LanguageOf(step.Script); lang != "" {
			data["language"] = lang
		}
		maps.Copy(data, step.Parameters)

		resp, err := conn.SendCommandWithTimeout("run_script", data, timeout)
		if err != nil {
			done <- err
			return
		}
		if success, ok := resp["success"].(bool); ok && !success {
			if msg, ok := resp["message"].(string); ok {
				done <- fmt.Errorf("script failed: %s", msg)
				return
			}
			done <- fmt.Errorf("script failed")
			return
		}
		done <- nil
	}()

	select {
	case <-ctx.Done():
		return ctx.Err()
	case <-time.After(timeout):
		return fmt.Errorf("step %s timed out after %v: %w", step.ID, timeout, errStepTimeout)
	case err := <-done:
		return err
	}
}

// executeWaitStep executes a wait step: sleeps for a given duration, no agent needed.
// The duration comes from TimeoutSeconds; when it is 0, parameters.seconds is used; if
// neither is set the default is 1 second.
func (e *Engine) executeWaitStep(ctx context.Context, exec *Execution, step models.WorkflowStep, ss *models.StepStatus) error {
	seconds := step.TimeoutSeconds
	if seconds <= 0 {
		if v, ok := step.Parameters["seconds"]; ok {
			if fv, ok := toFloat(v); ok && fv > 0 {
				seconds = int(fv)
			}
		}
	}
	if seconds <= 0 {
		seconds = 1
	}

	e.broadcastStepProgress(exec.Workflow.ID, step.ID, "running", fmt.Sprintf("waiting %ds", seconds))

	select {
	case <-ctx.Done():
		e.updateStepStatusRow(exec.Workflow.ID, step.ID, map[string]any{"status": "cancelled"})
		exec.setStepState(step.ID, func(s *models.StepStatus) {
			s.Status = "cancelled"
		})
		return ctx.Err()
	case <-time.After(time.Duration(seconds) * time.Second):
	}

	endTime := time.Now()
	e.updateStepStatusRow(exec.Workflow.ID, step.ID, map[string]any{"status": "completed", "end_time": endTime})
	waitEndedAt := endTime
	exec.setStepState(step.ID, func(s *models.StepStatus) {
		s.Status = "completed"
		s.EndTime = &waitEndedAt
	})
	e.broadcastStepProgress(exec.Workflow.ID, step.ID, "completed", "")
	return nil
}

// executeConditionStep evaluates a small declarative condition without using an agent.
// Parameters:
//   - value or actual: left-hand value
//   - operator/op: truthy, falsy, eq, ne, gt, gte, lt, lte, contains, not_contains
//   - expected: right-hand value for binary operators
//   - expression: optional bool shortcut
func (e *Engine) executeConditionStep(ctx context.Context, exec *Execution, step models.WorkflowStep, ss *models.StepStatus) error {
	if err := ctx.Err(); err != nil {
		e.updateStepStatusRow(exec.Workflow.ID, step.ID, map[string]any{"status": "cancelled"})
		exec.setStepState(step.ID, func(s *models.StepStatus) {
			s.Status = "cancelled"
		})
		return err
	}

	ok, message, err := evaluateCondition(step.Parameters)
	if err != nil {
		return e.failStep(ss, exec, step, err.Error())
	}
	// every false return from evaluateCondition carries a non-empty message, so no fallback default is needed.
	if !ok {
		return e.failStep(ss, exec, step, message)
	}

	endTime := time.Now()
	e.updateStepStatusRow(exec.Workflow.ID, step.ID, map[string]any{"status": "completed", "end_time": endTime, "message": message})
	condEndedAt := endTime
	exec.setStepState(step.ID, func(s *models.StepStatus) {
		s.Status = "completed"
		s.Message = message
		s.EndTime = &condEndedAt
	})
	e.broadcastStepProgress(exec.Workflow.ID, step.ID, "completed", message)
	return nil
}

// executeScreenshotStep asks a selected agent to capture a screenshot and broadcasts
// the returned image through the existing Dashboard screenshot event channel.
func (e *Engine) executeScreenshotStep(ctx context.Context, exec *Execution, step models.WorkflowStep, ss *models.StepStatus) error {
	conn, workerID, err := e.selectAgent(step.Workers, step.Requires)
	if err != nil {
		return e.failStep(ss, exec, step, err.Error())
	}
	e.reserveAgent(workerID)
	defer e.releaseAgent(workerID)

	timeout := time.Duration(step.TimeoutSeconds) * time.Second
	if timeout == 0 {
		timeout = 30 * time.Second
	}

	data := map[string]any{"timeout": int(timeout.Milliseconds())}
	maps.Copy(data, step.Parameters)

	done := make(chan map[string]any, 1)
	errCh := make(chan error, 1)
	go func() {
		resp, err := conn.SendCommandWithTimeout("screenshot.capture", data, timeout)
		if err != nil {
			errCh <- err
			return
		}
		done <- resp
	}()

	var resp map[string]any
	select {
	case <-ctx.Done():
		e.updateStepStatusRow(exec.Workflow.ID, step.ID, map[string]any{"status": "cancelled"})
		exec.setStepState(step.ID, func(s *models.StepStatus) {
			s.Status = "cancelled"
		})
		return ctx.Err()
	case <-time.After(timeout):
		return e.failStep(ss, exec, step, fmt.Sprintf("screenshot step timed out after %v", timeout))
	case err := <-errCh:
		return e.failStep(ss, exec, step, err.Error())
	case resp = <-done:
	}

	payload, err := screenshotPayload(resp)
	if err != nil {
		return e.failStep(ss, exec, step, err.Error())
	}
	payload["workflowId"] = exec.Workflow.ID
	payload["stepId"] = step.ID
	payload["workerId"] = workerID
	e.hub.BroadcastEvent("screenshot", payload)

	message := screenshotMessage(payload)
	endTime := time.Now()
	e.updateStepStatusRow(exec.Workflow.ID, step.ID, map[string]any{
		"status":    "completed",
		"end_time":  endTime,
		"worker_id": workerID,
		"message":   message,
	})
	exec.setStepState(step.ID, func(s *models.StepStatus) {
		s.Status = "completed"
		s.WorkerID = workerID
		s.Message = message
		s.EndTime = &endTime
	})
	e.broadcastStepProgress(exec.Workflow.ID, step.ID, "completed", message)
	return nil
}

func screenshotPayload(resp map[string]any) (map[string]any, error) {
	if resp == nil {
		return nil, fmt.Errorf("empty screenshot response")
	}
	if success, ok := resp["success"].(bool); ok && !success {
		return nil, fmt.Errorf("screenshot failed: %s", responseError(resp))
	}
	data, _ := resp["data"].(map[string]any)
	if data == nil {
		data = resp
	}
	if success, ok := data["success"].(bool); ok && !success {
		return nil, fmt.Errorf("screenshot failed: %s", responseError(data))
	}
	image, ok := data["image"].(string)
	if !ok || image == "" {
		return nil, fmt.Errorf("screenshot response missing image")
	}
	payload := make(map[string]any, len(data))
	maps.Copy(payload, data)
	return payload, nil
}

func responseError(resp map[string]any) string {
	if msg, ok := resp["error"].(string); ok && msg != "" {
		return msg
	}
	if msg, ok := resp["message"].(string); ok && msg != "" {
		return msg
	}
	return "unknown error"
}

func screenshotMessage(payload map[string]any) string {
	width, _ := numberAsInt(payload["width"])
	height, _ := numberAsInt(payload["height"])
	if width > 0 && height > 0 {
		return fmt.Sprintf("screenshot captured: %dx%d", width, height)
	}
	return "screenshot captured"
}

func numberAsInt(v any) (int, bool) {
	if f, ok := toFloat(v); ok {
		return int(f), true
	}
	if s, ok := v.(string); ok {
		n, err := strconv.Atoi(strings.TrimSpace(s))
		return n, err == nil
	}
	return 0, false
}

// toFloat leniently converts any JSON number to float64
func toFloat(v any) (float64, bool) {
	switch n := v.(type) {
	case float64:
		return n, true
	case float32:
		return float64(n), true
	case int:
		return float64(n), true
	case int64:
		return float64(n), true
	case json.Number:
		f, err := n.Float64()
		return f, err == nil
	}
	return 0, false
}
