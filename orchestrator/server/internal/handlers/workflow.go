package handlers

import (
	"net/http"
	"strconv"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/workflow"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

type WorkflowHandler struct {
	engine *workflow.Engine
	db     *gorm.DB
}

func NewWorkflowHandler(engine *workflow.Engine, db *gorm.DB) *WorkflowHandler {
	return &WorkflowHandler{
		engine: engine,
		db:     db,
	}
}

// CreateWorkflowRequest is the workflow creation request body.
type CreateWorkflowRequest struct {
	// Workflow name.
	Name string `json:"name" binding:"required" example:"monitor"`
	// Workflow description.
	Description string `json:"description" example:"single-step monitoring pipeline"`
	// Step list (type: script/wait/condition/screenshot; dependencies declared via dependsOn).
	Steps []models.WorkflowStep `json:"steps" binding:"required"`
	// Context shared across steps (parameter passing between steps).
	SharedContext map[string]any `json:"sharedContext"`
}

// ListWorkflowsResponse is the workflow list response.
type ListWorkflowsResponse struct {
	Success bool              `json:"success" example:"true"`
	Data    []models.Workflow `json:"data"`
}

// WorkflowDetailData is the workflow detail payload.
type WorkflowDetailData struct {
	// Workflow ID.
	ID uint `json:"id" example:"1"`
	// Name.
	Name string `json:"name" example:"monitor"`
	// Description.
	Description string `json:"description" example:"single-step monitoring pipeline"`
	// Status: pending/running/completed/failed/cancelled.
	Status string `json:"status" example:"completed"`
	// Step definition list.
	Steps []models.WorkflowStep `json:"steps"`
	// Shared context snapshot.
	SharedContext map[string]any `json:"sharedContext"`
	// Live status of each step (stepId → status).
	StepStatus map[string]any `json:"stepStatus"`
	// Creation time (milliseconds).
	CreatedTime int64 `json:"createdTime" example:"1712937600000"`
	// Start time (milliseconds, 0 if not started).
	StartTime int64 `json:"startTime" example:"1712937610000"`
	// End time (milliseconds, 0 if not finished).
	EndTime int64 `json:"endTime" example:"1712937620000"`
}

// WorkflowDetailResponse is the workflow detail response.
type WorkflowDetailResponse struct {
	Success bool               `json:"success" example:"true"`
	Data    WorkflowDetailData `json:"data"`
}

// WorkerEntry is a workflow worker (deduplicated agent).
type WorkerEntry struct {
	// Agent ID
	WorkerID string `json:"workerId" example:"agent-001"`
	// ID of the first step handled by this worker.
	StepID string `json:"stepId" example:"s1"`
	// Step status.
	Status string `json:"status" example:"completed"`
	// Start time (milliseconds).
	StartTime int64 `json:"startTime" example:"1712937610000"`
	// End time (milliseconds).
	EndTime int64 `json:"endTime" example:"1712937620000"`
}

// WorkerListResponse is the workflow worker list response.
type WorkerListResponse struct {
	Success bool          `json:"success" example:"true"`
	Data    []WorkerEntry `json:"data"`
}

// StepStatusResponse is the single-step status response (DB record merged with the
// engine's in-memory snapshot).
type StepStatusResponse struct {
	Success bool              `json:"success" example:"true"`
	Data    models.StepStatus `json:"data"`
}

// HandleList lists workflows.
// @Summary      Workflow list
// @Description  Returns all workflow records (including status: pending/running/completed/failed/cancelled); readable by any logged-in user
// @Tags         workflows
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  ListWorkflowsResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      500  {object}  ErrorResponse "Database query failed"
// @Router       /workflows [get]
func (h *WorkflowHandler) HandleList(c *gin.Context) {
	workflows, err := h.engine.ListWorkflows()
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": err.Error()})
		return
	}

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data":    workflows,
	})
}

// HandleListTemplates returns the built-in workflow template catalog (read-only,
// accessible to all logged-in users).
// @Summary      Workflow template catalog
// @Description  Built-in templates: single-step monitoring / parallel collection / serial pipeline / fan-out / standalone step types wait-condition-screenshot; usable directly as the steps skeleton for creating a workflow
// @Tags         workflows
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{} "data is the template array (name/description/steps)"
// @Failure      401  {object}  ErrorResponse
// @Router       /workflow-templates [get]
func (h *WorkflowHandler) HandleListTemplates(c *gin.Context) {
	templates := workflow.BuiltinTemplates()
	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data":    templates,
	})
}

// HandleGet returns workflow details.
// @Summary      Workflow details
// @Description  Returns the workflow definition, step statuses, and shared context snapshot (both running and finished workflows can be queried)
// @Tags         workflows
// @Produce      json
// @Security     BearerAuth
// @Param        id  path  int  true  "Workflow ID"  example(1)
// @Success      200  {object}  WorkflowDetailResponse
// @Failure      400  {object}  ErrorResponse "id is not a number"
// @Failure      401  {object}  ErrorResponse
// @Failure      404  {object}  ErrorResponse "Workflow not found"
// @Router       /workflows/{id} [get]
func (h *WorkflowHandler) HandleGet(c *gin.Context) {
	id, err := strconv.ParseUint(c.Param("id"), 10, 64)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid id"})
		return
	}

	wf, stepStatuses, err := h.engine.GetWorkflow(uint(id))
	if err != nil {
		c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "workflow not found"})
		return
	}

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data": gin.H{
			"id":            wf.ID,
			"name":          wf.Name,
			"description":   wf.Description,
			"status":        wf.Status,
			"steps":         wf.GetSteps(),
			"sharedContext": wf.GetContext(),
			"stepStatus":    stepStatuses,
			"createdTime":   wf.CreatedAt.UnixMilli(),
			"startTime":     wf.StartTime,
			"endTime":       wf.EndTime,
		},
	})
}

// HandleCreate creates and submits a workflow.
// @Summary      Create a workflow
// @Description  Validates the step definitions (dependency relations / worker existence) then submits to the engine; rolls back the DB record if scheduling fails; requires workflows:run permission
// @Tags         workflows
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  CreateWorkflowRequest  true  "Workflow definition"
// @Success      200  {object}  map[string]interface{} "data.workflowId is the new workflow ID"
// @Failure      400  {object}  ErrorResponse "Step validation failed or malformed request body"
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      500  {object}  ErrorResponse "Serialization or DB write failed"
// @Router       /workflows [post]
func (h *WorkflowHandler) HandleCreate(c *gin.Context) {
	var req CreateWorkflowRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}
	h.handleCreateParsed(c, req)
}

// handleCreateParsed handles a creation request whose body has already been bound
// (extracted as a separate method so tests can directly construct requests with
// non-serializable values and cover the SetSteps/SetContext serialization-failure
// branches).
func (h *WorkflowHandler) handleCreateParsed(c *gin.Context, req CreateWorkflowRequest) {
	wf := &models.Workflow{
		Name:        req.Name,
		Description: req.Description,
		Status:      "pending",
	}
	if err := wf.SetSteps(req.Steps); err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": err.Error()})
		return
	}
	if req.SharedContext != nil {
		if err := wf.SetContext(req.SharedContext); err != nil {
			c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": err.Error()})
			return
		}
	}

	if err := h.db.Create(wf).Error; err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": err.Error()})
		return
	}

	if err := h.engine.Submit(wf); err != nil {
		// Roll back the just-created invalid workflow so no bad record stuck in
		// pending remains in the database.
		h.db.Unscoped().Delete(&models.StepStatus{}, "workflow_id = ?", wf.ID)
		h.db.Unscoped().Delete(wf)
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "workflow.create", wf.Name, map[string]any{
		"workflow_id": wf.ID,
		"workflow":    wf.Name,
		"ip":          c.ClientIP(),
	})

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data": gin.H{
			"workflowId": wf.ID,
		},
	})
}

// HandleCancel cancels a workflow.
// @Summary      Cancel a workflow
// @Description  Cancels a running workflow (notifies the engine to stop subsequent steps) and writes an audit log; requires workflows:run permission
// @Tags         workflows
// @Produce      json
// @Security     BearerAuth
// @Param        id  path  int  true  "Workflow ID"  example(1)
// @Success      200  {object}  SuccessResponse
// @Failure      400  {object}  ErrorResponse "id is not a number or the workflow cannot be cancelled"
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /workflows/{id}/cancel [post]
func (h *WorkflowHandler) HandleCancel(c *gin.Context) {
	id, err := strconv.ParseUint(c.Param("id"), 10, 64)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid id"})
		return
	}

	if err := h.engine.Cancel(uint(id)); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "workflow.cancel", c.Param("id"), map[string]any{
		"workflow_id": id,
		"ip":          c.ClientIP(),
	})

	c.JSON(http.StatusOK, gin.H{"success": true})
}

// HandleGetWorkers lists workflow workers.
// @Summary      Workflow worker list
// @Description  Aggregates worker (agent) information deduplicated by workerId from step statuses; readable by any logged-in user
// @Tags         workflows
// @Produce      json
// @Security     BearerAuth
// @Param        id  path  int  true  "Workflow ID"  example(1)
// @Success      200  {object}  WorkerListResponse
// @Failure      400  {object}  ErrorResponse "id is not a number"
// @Failure      401  {object}  ErrorResponse
// @Router       /workflows/{id}/workers [get]
func (h *WorkflowHandler) HandleGetWorkers(c *gin.Context) {
	id, err := strconv.ParseUint(c.Param("id"), 10, 64)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid id"})
		return
	}

	var stepStatuses []models.StepStatus
	h.db.Where("workflow_id = ?", uint(id)).Find(&stepStatuses)

	workers := make([]gin.H, 0)
	seen := make(map[string]bool)
	for _, status := range stepStatuses {
		if status.WorkerID == "" || seen[status.WorkerID] {
			continue
		}
		seen[status.WorkerID] = true
		workers = append(workers, gin.H{
			"workerId":  status.WorkerID,
			"stepId":    status.StepID,
			"status":    status.Status,
			"startTime": status.StartTime,
			"endTime":   status.EndTime,
		})
	}

	c.JSON(http.StatusOK, gin.H{"success": true, "data": workers})
}

// HandleGetStepStatus returns the live status of a single step.
// @Summary      Workflow step status
// @Description  Merges the DB record with the engine's in-memory snapshot to return a step's live execution status (status/message/workerId/start and end times); readable by any logged-in user
// @Tags         workflows
// @Produce      json
// @Security     BearerAuth
// @Param        id      path  int     true  "Workflow ID"  example(1)
// @Param        stepId  path  string  true  "Step ID"      example(s1)
// @Success      200  {object}  StepStatusResponse
// @Failure      400  {object}  ErrorResponse "id is not a number"
// @Failure      401  {object}  ErrorResponse
// @Failure      404  {object}  ErrorResponse "Step status record not found"
// @Router       /workflows/{id}/steps/{stepId}/status [get]
func (h *WorkflowHandler) HandleGetStepStatus(c *gin.Context) {
	id, err := strconv.ParseUint(c.Param("id"), 10, 64)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid id"})
		return
	}
	stepID := c.Param("stepId")

	var status models.StepStatus
	if err := h.db.Where("workflow_id = ? AND step_id = ?", uint(id), stepID).First(&status).Error; err != nil {
		c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "step not found"})
		return
	}

	if execution, ok := h.engine.GetExecution(uint(id)); ok {
		if state, ok := execution.StepSnapshot(stepID); ok {
			status.Status = state.Status
			status.Message = state.Message
			status.WorkerID = state.WorkerID
			if state.StartTime != nil {
				status.StartTime = state.StartTime
			}
			if state.EndTime != nil {
				status.EndTime = state.EndTime
			}
		}
	}

	c.JSON(http.StatusOK, gin.H{"success": true, "data": status})
}
