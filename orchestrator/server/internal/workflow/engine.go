package workflow

import (
	"context"
	"encoding/json"
	"fmt"
	"log"
	"sync"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/scripts"
	ws "github.com/cuihaitao/wingman/orchestrator/server/pkg/websocket"
	"gorm.io/gorm"
)

// Engine is the workflow engine
type Engine struct {
	db       *gorm.DB
	registry *agent.Registry
	hub      *ws.Hub
	store    scripts.Store
	running  map[uint]*Execution
	mu       sync.RWMutex
	// inflight tracks the number of steps each agent is currently executing, for load-balancing selection.
	inflight map[string]int
}

// Execution is a workflow currently running
type Execution struct {
	Workflow  *models.Workflow
	Steps     []models.WorkflowStep
	StepState map[string]*models.StepStatus
	cancel    context.CancelFunc

	// mu guards concurrent access to step states in StepState:
	// the scheduler goroutine (execute/findReadySteps) and HTTP queries
	// (GetStepStateSnapshot) race with the step execution goroutine's state
	// updates.
	mu sync.RWMutex
}

// setStepState updates a step's status fields under the write lock.
func (exec *Execution) setStepState(stepID string, fn func(*models.StepStatus)) {
	exec.mu.Lock()
	defer exec.mu.Unlock()
	if ss, ok := exec.StepState[stepID]; ok {
		fn(ss)
	}
}

// stepSnapshot returns a value copy of a step's status under the read lock.
func (exec *Execution) StepSnapshot(stepID string) (models.StepStatus, bool) {
	exec.mu.RLock()
	defer exec.mu.RUnlock()
	ss, ok := exec.StepState[stepID]
	if !ok {
		return models.StepStatus{}, false
	}
	return *ss, true
}

// stepStatusIn reports whether a step's status matches one of the given values (read lock).
func (exec *Execution) stepStatusIn(stepID string, statuses ...string) bool {
	exec.mu.RLock()
	defer exec.mu.RUnlock()
	ss, ok := exec.StepState[stepID]
	if !ok {
		return false
	}
	for _, s := range statuses {
		if ss.Status == s {
			return true
		}
	}
	return false
}

// anyStepStatus reports whether any step is in the given status (read lock).
func (exec *Execution) anyStepStatus(status string) bool {
	exec.mu.RLock()
	defer exec.mu.RUnlock()
	for _, ss := range exec.StepState {
		if ss.Status == status {
			return true
		}
	}
	return false
}

// NewEngine creates a workflow engine
func NewEngine(db *gorm.DB, registry *agent.Registry, hub *ws.Hub, scriptsDir string) *Engine {
	return &Engine{
		db:       db,
		registry: registry,
		hub:      hub,
		store:    scripts.NewStore(scriptsDir),
		running:  make(map[uint]*Execution),
		inflight: make(map[string]int),
	}
}

// Submit submits a workflow for execution
func (e *Engine) Submit(workflow *models.Workflow) error {
	steps := workflow.GetSteps()
	if len(steps) == 0 {
		return fmt.Errorf("workflow has no steps")
	}

	// validate the steps
	if err := e.validateSteps(steps); err != nil {
		return fmt.Errorf("invalid workflow steps: %w", err)
	}

	// detect DAG cycles
	if err := e.detectCycle(steps); err != nil {
		return err
	}

	// set status to running
	now := time.Now()
	workflow.Status = "running"
	workflow.StartTime = &now
	e.db.Save(workflow)

	// create step statuses
	stepState := make(map[string]*models.StepStatus)
	for _, step := range steps {
		ss := &models.StepStatus{
			WorkflowID: workflow.ID,
			StepID:     step.ID,
			Name:       step.Name,
			Status:     "pending",
		}
		e.db.Create(ss)
		stepState[step.ID] = ss
	}

	ctx, cancel := context.WithCancel(context.Background())
	exec := &Execution{
		Workflow:  workflow,
		Steps:     steps,
		StepState: stepState,
		cancel:    cancel,
	}

	e.mu.Lock()
	e.running[workflow.ID] = exec
	e.mu.Unlock()

	// broadcast the workflow submitted event
	e.hub.BroadcastEvent("workflow", map[string]any{
		"event": "submitted",
		"data":  e.workflowToJSON(workflow, stepState),
	})

	// execute asynchronously
	go e.execute(ctx, exec)

	return nil
}

// Cancel cancels a workflow
func (e *Engine) Cancel(workflowID uint) error {
	e.mu.Lock()
	exec, ok := e.running[workflowID]
	if ok {
		delete(e.running, workflowID)
	}
	e.mu.Unlock()

	if !ok {
		return fmt.Errorf("workflow not running")
	}

	// Commit the terminal status (conditional write + persist before waking): only
	// rows still running may be changed to cancelled, to avoid overwriting the
	// completed/failed status written by execute; and the write must happen before
	// exec.cancel() — once the runner is woken by ctx it immediately races toward
	// its own terminal-status write, so waking first and persisting second turns
	// the two sides into a pure race (with -race -count=50 the runner was observed
	// persisting a wrongly-computed completed first, letting Cancel yield to the
	// wrong terminal status and returning 400 to the user). Persisting first
	// guarantees the cancellation installs the terminal status before the runner
	// wakes; the runner's write only yields, and neither interleaving has a
	// winner problem.
	now := time.Now()
	res := e.db.Model(&models.Workflow{}).
		Where("id = ? AND status = ?", workflowID, "running").
		Updates(map[string]any{"status": "cancelled", "end_time": now})
	if res.Error != nil {
		return res.Error
	}
	if res.RowsAffected == 0 {
		// Extremely narrow window: execute already wrote a terminal status before
		// the persist — the workflow finished, nothing to cancel. Align with the
		// existing "not running" contract (it is still in the map only because
		// execute's defer removes it later than its terminal write). Skip canceling
		// ctx, marking steps skipped, and broadcasting here: the precondition of
		// those three steps, "cancellation takes effect", no longer holds, and the
		// runner is already wrapping up so there is nothing more to stop.
		log.Printf("[WorkflowEngine] Cancel %d: workflow already reached a terminal status, cancellation yields", workflowID)
		return fmt.Errorf("workflow not running")
	}

	// The terminal status is installed; only now stop the runner: the selects
	// inside steps wake up and mark running steps cancelled, and the runner's
	// terminal-status write then yields to the persisted cancelled.
	exec.cancel()

	e.db.Model(&models.StepStatus{}).Where("workflow_id = ? AND status = ?", workflowID, "pending").
		Update("status", "skipped")

	e.hub.BroadcastEvent("workflow", map[string]any{
		"event": "status_changed",
		"data": map[string]any{
			"workflowId": workflowID,
			"status":     "cancelled",
		},
	})

	return nil
}

// GetExecution fetches a running workflow
func (e *Engine) GetExecution(workflowID uint) (*Execution, bool) {
	e.mu.RLock()
	defer e.mu.RUnlock()
	exec, ok := e.running[workflowID]
	return exec, ok
}

// ListWorkflows lists all workflows
func (e *Engine) ListWorkflows() ([]models.Workflow, error) {
	var workflows []models.Workflow
	err := e.db.Order("created_at DESC").Find(&workflows).Error
	return workflows, err
}

// GetWorkflow fetches a single workflow (including step statuses)
func (e *Engine) GetWorkflow(id uint) (*models.Workflow, []models.StepStatus, error) {
	var workflow models.Workflow
	if err := e.db.First(&workflow, id).Error; err != nil {
		return nil, nil, err
	}

	var stepStatuses []models.StepStatus
	e.db.Where("workflow_id = ?", id).Order("step_id").Find(&stepStatuses)

	return &workflow, stepStatuses, nil
}

// failStep marks a step as failed
func (e *Engine) failStep(ss *models.StepStatus, exec *Execution, step models.WorkflowStep, msg string) error {
	endTime := time.Now()
	e.updateStepStatusRow(exec.Workflow.ID, step.ID, map[string]any{"status": "failed", "end_time": endTime, "message": msg})
	exec.setStepState(step.ID, func(s *models.StepStatus) {
		s.Status = "failed"
		s.Message = msg
		s.EndTime = &endTime
	})

	e.broadcastStepProgress(exec.Workflow.ID, step.ID, "failed", msg)

	log.Printf("[WorkflowEngine] Step %s failed: %s", step.ID, msg)
	return fmt.Errorf("step %s failed: %s", step.ID, msg)
}

// broadcastStepProgress broadcasts step progress
func (e *Engine) broadcastStepProgress(workflowID uint, stepID, status, message string) {
	e.hub.BroadcastEvent("workflow", map[string]any{
		"event": "progress",
		"data": map[string]any{
			"workflowId": workflowID,
			"stepId":     stepID,
			"status":     status,
			"message":    message,
		},
	})
}

// workflowToJSON converts a workflow to the frontend JSON shape
func (e *Engine) workflowToJSON(w *models.Workflow, stepState map[string]*models.StepStatus) map[string]any {
	steps := w.GetSteps()
	stepsJSON, _ := json.Marshal(steps)
	stepsData := []any{}
	json.Unmarshal(stepsJSON, &stepsData)

	stepStatusMap := map[string]any{}
	for id, ss := range stepState {
		stepStatusMap[id] = map[string]any{
			"stepId":    ss.StepID,
			"name":      ss.Name,
			"status":    ss.Status,
			"workerId":  ss.WorkerID,
			"message":   ss.Message,
			"startTime": ss.StartTime,
			"endTime":   ss.EndTime,
		}
	}

	return map[string]any{
		"id":          w.ID,
		"name":        w.Name,
		"description": w.Description,
		"status":      w.Status,
		"steps":       stepsData,
		"stepStatus":  stepStatusMap,
		"createdTime": w.CreatedAt.UnixMilli(),
		"startTime":   w.StartTime,
		"endTime":     w.EndTime,
	}
}
