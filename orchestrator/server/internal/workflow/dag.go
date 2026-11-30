package workflow

import (
	"context"
	"fmt"
	"log"
	"sync"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
)

// execute runs a workflow (DAG scheduling)
func (e *Engine) execute(ctx context.Context, exec *Execution) {
	defer func() {
		e.mu.Lock()
		delete(e.running, exec.Workflow.ID)
		e.mu.Unlock()
	}()

	// execute steps in topological order
	completed := make(map[string]bool)
	failed := false

	for {
		if failed {
			break
		}

		select {
		case <-ctx.Done():
			return
		default:
		}

		// find executable steps (all dependencies completed)
		ready := e.findReadySteps(exec, completed)
		if len(ready) == 0 {
			// check whether all steps are done
			if len(completed) == len(exec.Steps) {
				break
			}
			// steps remain but none is ready → deadlock or wait; check again shortly.
			// Note: a failed step is always marked completed (completed[s.ID]=true is
			// written by the step goroutine as a fallback), so no early break on
			// failure status is needed here.
			time.Sleep(500 * time.Millisecond)
			continue
		}

		// execute ready steps concurrently
		var wg sync.WaitGroup
		var mu sync.Mutex
		for _, step := range ready {
			wg.Add(1)
			go func(s models.WorkflowStep) {
				defer wg.Done()
				err := e.executeStep(ctx, exec, s)
				mu.Lock()
				if err != nil {
					failed = true
				}
				completed[s.ID] = true
				mu.Unlock()
			}(step)
		}
		wg.Wait()
	}

	// Determine the final status. If ctx was canceled, the terminal status must be
	// cancelled — canceled steps have status cancelled, not failed, so
	// anyStepStatus("failed") misses them and would wrongly compute completed
	// (with -race -count=50 the runner was observed persisting the wrong completed
	// first). Even though the conditional write on the persistence side gives way,
	// the computed terminal status must stay honest: if other paths cancel ctx in
	// the future (engine shutdown, timeout policy), this no longer relies on the
	// ordering assumption that Cancel persists first.
	finalStatus := "completed"
	switch {
	case ctx.Err() != nil:
		finalStatus = "cancelled"
	case exec.anyStepStatus("failed"):
		finalStatus = "failed"
	}

	// Commit the terminal status: only rows still running may be moved to a
	// terminal status (later writer yields, for the reasons documented on the
	// Cancel side). In the normal cancel path Cancel persists first, so the runner
	// necessarily yields here; this side's own write only takes effect when no
	// cancellation happened or cancellation landed after the terminal write.
	now := time.Now()
	res := e.db.Model(&models.Workflow{}).
		Where("id = ? AND status = ?", exec.Workflow.ID, "running").
		Updates(map[string]any{"status": finalStatus, "end_time": now})
	switch {
	case res.Error != nil:
		log.Printf("[WorkflowEngine] Workflow %d failed to write terminal status: %v", exec.Workflow.ID, res.Error)
	case res.RowsAffected == 0:
		// Cancel persisted first: cancelled wins as the terminal status; discard
		// this side's terminal status and broadcast, otherwise the frontend would
		// receive a status_changed inconsistent with the database.
		log.Printf("[WorkflowEngine] Workflow %d was already cancelled, terminal write yields (discarding %s)",
			exec.Workflow.ID, finalStatus)
		return
	}

	e.hub.BroadcastEvent("workflow", map[string]any{
		"event": "status_changed",
		"data": map[string]any{
			"workflowId": exec.Workflow.ID,
			"status":     finalStatus,
		},
	})

	log.Printf("[WorkflowEngine] Workflow %d reached terminal status: %s", exec.Workflow.ID, finalStatus)
}

// findReadySteps returns all ready steps whose dependencies are satisfied
func (e *Engine) findReadySteps(exec *Execution, completed map[string]bool) []models.WorkflowStep {
	var ready []models.WorkflowStep
	for _, step := range exec.Steps {
		if completed[step.ID] {
			continue
		}
		if exec.stepStatusIn(step.ID, "running", "completed", "failed") {
			continue
		}

		allDepsDone := true
		for _, dep := range step.DependsOn {
			if !completed[dep] {
				allDepsDone = false
				break
			}
			// check whether the dependency step failed
			if exec.stepStatusIn(dep, "failed") {
				// dependency failed → skip this step
				e.db.Model(&models.StepStatus{}).Where("workflow_id = ? AND step_id = ?", exec.Workflow.ID, step.ID).
					Updates(map[string]any{"status": "skipped", "message": "dependency failed"})
				exec.setStepState(step.ID, func(ss *models.StepStatus) {
					ss.Status = "skipped"
				})
				completed[step.ID] = true
				allDepsDone = false
				break
			}
		}
		if allDepsDone {
			ready = append(ready, step)
		}
	}
	return ready
}

// detectCycle checks whether the DAG has a cycle. Returns an error (including
// the cycle path) or nil.
func (e *Engine) detectCycle(steps []models.WorkflowStep) error {
	// build adjacency list: stepID -> []dependentStepIDs
	graph := make(map[string][]string)
	stepIDs := make(map[string]bool)
	for _, step := range steps {
		stepIDs[step.ID] = true
		for _, dep := range step.DependsOn {
			graph[dep] = append(graph[dep], step.ID)
		}
	}

	// per-node visit state: 0=unvisited, 1=in progress (current recursion stack), 2=done
	visited := make(map[string]int)
	path := make([]string, 0)

	var dfs func(string) error
	dfs = func(node string) error {
		visited[node] = 1 // mark as in progress
		path = append(path, node)

		for _, neighbor := range graph[node] {
			switch visited[neighbor] {
			case 0:
				if err := dfs(neighbor); err != nil {
					return err
				}
			case 1:
				// cycle found
				cycleStart := -1
				for i, p := range path {
					if p == neighbor {
						cycleStart = i
						break
					}
				}
				cyclePath := append(path[cycleStart:], neighbor)
				return fmt.Errorf("dependency cycle detected: %v", cyclePath)
			case 2:
				// already finished via another path, nothing to do
			}
		}

		visited[node] = 2 // mark as done
		path = path[:len(path)-1]
		return nil
	}

	// start DFS from every node (covers isolated nodes)
	for id := range stepIDs {
		if visited[id] == 0 {
			if err := dfs(id); err != nil {
				return err
			}
		}
	}
	return nil
}

// validateSteps validates step configuration
func (e *Engine) validateSteps(steps []models.WorkflowStep) error {
	seenIDs := make(map[string]bool)
	stepIDs := make(map[string]bool)

	for i := range steps {
		// check that the ID is non-empty
		if steps[i].ID == "" {
			return fmt.Errorf("step has empty ID")
		}

		// check that the ID is unique
		if seenIDs[steps[i].ID] {
			return fmt.Errorf("duplicate step ID: %s", steps[i].ID)
		}
		seenIDs[steps[i].ID] = true
		stepIDs[steps[i].ID] = true

		// normalize the step type (default script)
		stepType := steps[i].Type
		if stepType == "" {
			stepType = "script"
			steps[i].Type = stepType
		}
		switch stepType {
		case "script":
			// validate that the script path is valid and inside the scripts directory
			scriptPath, err := e.store.Resolve(steps[i].Script)
			if err != nil {
				return fmt.Errorf("step %s: invalid script path %q: %w", steps[i].ID, steps[i].Script, err)
			}
			// store the resolved absolute path back into the slice element (for executeStep)
			steps[i].Script = scriptPath
		case "wait":
			// wait steps need no script; duration comes from TimeoutSeconds or parameters.seconds
		case "condition":
			if err := validateConditionStep(steps[i]); err != nil {
				return err
			}
		case "screenshot":
			// screenshot steps need no script; executed via the runtime remote command screenshot.capture.
		default:
			return fmt.Errorf("step %s: unknown step type %q (supported: script, wait, condition, screenshot)", steps[i].ID, stepType)
		}

		// check that dependencies exist
		for _, dep := range steps[i].DependsOn {
			if !seenIDs[dep] {
				// the dependency may be defined after this step; allow for now
				// cycles are caught in detectCycle
			}
		}
	}

	// check again that all dependencies point to valid steps
	for _, step := range steps {
		for _, dep := range step.DependsOn {
			if !stepIDs[dep] {
				return fmt.Errorf("step %s: dependency %q does not exist", step.ID, dep)
			}
		}
	}

	return nil
}
