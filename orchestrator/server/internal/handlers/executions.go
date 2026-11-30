package handlers

import (
	"crypto/rand"
	"encoding/hex"
	"errors"
	"fmt"
	"net/http"
	"strconv"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// ExecutionHandler queries execution records (ADR: Execution as the Platform Core Object).
// v1 is read-only: list + detail. Execution records are produced by execution paths
// such as run_script/batch/workflow (run_script is currently wired up); this handler
// does not change execution semantics.
type ExecutionHandler struct {
	db *gorm.DB
}

// NewExecutionHandler constructs an execution record query handler.
func NewExecutionHandler(db *gorm.DB) *ExecutionHandler {
	return &ExecutionHandler{db: db}
}

// newExecutionID generates a globally unique execution ID (hex of 16 random bytes, collision probability negligible).
// Execution records use executionId as a unique index and as the attachment point for logs/audits/Artifacts.
func newExecutionID() string {
	buf := make([]byte, 16)
	if _, err := rand.Read(buf); err != nil {
		return fmt.Sprintf("exec_%d", time.Now().UnixNano())
	}
	return hex.EncodeToString(buf)
}

// HandleList GET /api/executions?page=&pageSize=&status=&agentId=
// Returns a paginated list in reverse creation order (ExecutionView expands the Result/Artifacts JSON).
// @Summary      List execution records
// @Description  Returns execution records in reverse chronological order with pagination, supports status/agentId filtering; any logged-in user can access
// @Tags         executions
// @Produce      json
// @Security     BearerAuth
// @Param        page       query int    false "Page number (default 1)"
// @Param        pageSize   query int    false "Items per page (default 20, max 100)"
// @Param        status     query string false "Filter by status (queued/running/succeeded/failed/cancelled/timeout/lost)"
// @Param        agentId    query string false "Filter by executing agent"
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Router       /executions [get]
func (h *ExecutionHandler) HandleList(c *gin.Context) {
	page, _ := strconv.Atoi(c.DefaultQuery("page", "1"))
	pageSize, _ := strconv.Atoi(c.DefaultQuery("pageSize", "20"))
	if page < 1 {
		page = 1
	}
	if pageSize < 1 || pageSize > 100 {
		pageSize = 20
	}

	q := h.db.Model(&models.Execution{})
	if status := c.Query("status"); status != "" {
		q = q.Where("status = ?", status)
	}
	if agentID := c.Query("agentId"); agentID != "" {
		q = q.Where("agent_id = ?", agentID)
	}

	var total int64
	q.Count(&total)

	var records []models.Execution
	q.Order("id DESC").Offset((page - 1) * pageSize).Limit(pageSize).Find(&records)

	items := make([]models.ExecutionView, 0, len(records))
	for _, r := range records {
		items = append(items, r.ToView())
	}

	c.JSON(http.StatusOK, gin.H{
		"success":  true,
		"data":     items,
		"total":    total,
		"page":     page,
		"pageSize": pageSize,
	})
}

// HandleGet GET /api/executions/:id -- details of a single execution record.
// @Summary      Execution record details
// @Description  Returns a single execution record by its auto-increment database id (ExecutionView); any logged-in user can access
// @Tags         executions
// @Produce      json
// @Security     BearerAuth
// @Param        id  path  uint  true  "auto-increment execution record id"
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse "invalid id"
// @Failure      401  {object}  ErrorResponse
// @Failure      404  {object}  ErrorResponse "record not found"
// @Failure      500  {object}  ErrorResponse
// @Router       /executions/{id} [get]
func (h *ExecutionHandler) HandleGet(c *gin.Context) {
	id, err := strconv.Atoi(c.Param("id"))
	if err != nil || id <= 0 {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid execution id"})
		return
	}

	var rec models.Execution
	if err := h.db.First(&rec, id).Error; err != nil {
		if errors.Is(err, gorm.ErrRecordNotFound) {
			c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "execution not found"})
			return
		}
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "query execution: " + err.Error()})
		return
	}

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data":    rec.ToView(),
	})
}
