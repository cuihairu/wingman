package handlers

import (
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"sort"
	"strings"
	"sync"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/scripts"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// fan-out concurrency limit: maximum parallel agent commands in one batch dispatch
const maxBatchConcurrency = 8

// selector item limit: prevents an accidentally oversized list from overwhelming the request
const maxBatchSelectorItems = 500

// BatchAgentSelector batch target selector
// @Description Target selection for batch operations; either agentIds or tags may be non-empty,
// @Description and supplying both takes the union (OR). Zero matches return total=0 rather than an error.
type BatchAgentSelector struct {
	// agentIds list of target agent IDs
	AgentIDs []string `json:"agentIds,omitempty" example:"agent-001"`
	// tags match by tag (a member is selected if any tag matches)
	Tags []string `json:"tags,omitempty" example:"prod"`
}

// BatchRunScriptRequest batch run-script request
type BatchRunScriptRequest struct {
	BatchAgentSelector
	// Path script path relative to the scripts directory (the same path is dispatched to every agent)
	Path string `json:"path" binding:"required" example:"demo.lua"`
}

// BatchStopScriptRequest batch stop-script request
type BatchStopScriptRequest struct {
	BatchAgentSelector
	// ExecutionID execution ID (equal to the script name, consistent with single-agent stop_script)
	ExecutionID string `json:"executionId" binding:"required" example:"demo"`
}

// BatchTriggerRequest batch trigger dispatch request (trigger.add semantics,
// with config fields identical to single-agent trigger.add)
type BatchTriggerRequest struct {
	BatchAgentSelector
	TriggerConfigRequest
}

// BatchAgentResult batch operation result for a single agent
type BatchAgentResult struct {
	AgentID string `json:"agentId" example:"agent-001"`
	Success bool   `json:"success" example:"true"`
	// Error failure reason ("agent offline" / command error details, etc.)
	Error string `json:"error,omitempty" example:"agent offline"`
}

// BatchSummary batch operation summary
// @Description Partial failure is not an overall failure: HTTP 200, flagged per agent in results.
type BatchSummary struct {
	// Total number of matched target agents
	Total int `json:"total" example:"5"`
	// Succeeded number of successful agents
	Succeeded int `json:"succeeded" example:"3"`
	// Failed number of failed agents (including offline)
	Failed int `json:"failed" example:"2"`
	// Results per-agent results (in target order)
	Results []BatchAgentResult `json:"results"`
}

// BatchHandler batch operation handler: fans out existing agent commands by selector
// (run_script / stop_script / trigger.add), without introducing new commands or transport channels.
type BatchHandler struct {
	db       *gorm.DB
	registry *agent.Registry
	store    scripts.Store
}

// NewBatchHandler creates a batch operation handler
func NewBatchHandler(db *gorm.DB, scriptsDir string, registry *agent.Registry) *BatchHandler {
	return &BatchHandler{
		db:       db,
		registry: registry,
		store:    scripts.NewStore(scriptsDir),
	}
}

// batch selector validation errors
var (
	errBatchEmptySelector    = errors.New("selector requires agentIds or tags")
	errBatchSelectorTooLarge = fmt.Errorf("selector supports at most %d items", maxBatchSelectorItems)
)

// parseBatchSelector cleans the selector entries and validates them: both empty → error; either over the limit → error.
// Returns the cleaned (agentIds, tags).
func parseBatchSelector(agentIDs, tags []string) ([]string, []string, error) {
	clean := func(items []string) []string {
		out := make([]string, 0, len(items))
		for _, v := range items {
			if v = strings.TrimSpace(v); v != "" {
				out = append(out, v)
			}
		}
		return out
	}
	ids := clean(agentIDs)
	tagList := clean(tags)
	if len(ids) == 0 && len(tagList) == 0 {
		return nil, nil, errBatchEmptySelector
	}
	if len(ids) > maxBatchSelectorItems || len(tagList) > maxBatchSelectorItems {
		return nil, nil, errBatchSelectorTooLarge
	}
	return ids, tagList, nil
}

// resolveTargets resolves the union of targets from a registry snapshot (exact agentIds matches ∪ any tag match),
// deduplicates and returns them sorted by AgentID (the registry is a map with random iteration order; sorting
// makes the result deterministic).
func (h *BatchHandler) resolveTargets(agentIDs, tags []string) []*agent.AgentInfo {
	return resolveBatchTargets(h.registry, agentIDs, tags)
}

// resolveBatchTargets stateless version of resolveTargets (reused by asset sync and other batch dispatches).
func resolveBatchTargets(registry *agent.Registry, agentIDs, tags []string) []*agent.AgentInfo {
	idSet := make(map[string]bool, len(agentIDs))
	tagSet := make(map[string]bool, len(tags))
	for _, id := range agentIDs {
		idSet[id] = true
	}
	for _, t := range tags {
		tagSet[t] = true
	}

	seen := map[string]bool{}
	targets := make([]*agent.AgentInfo, 0)
	for _, info := range registry.List() {
		matched := idSet[info.AgentID]
		if !matched {
			for _, t := range info.Tags {
				if tagSet[t] {
					matched = true
					break
				}
			}
		}
		if !matched || seen[info.AgentID] {
			continue
		}
		seen[info.AgentID] = true
		targets = append(targets, info)
	}
	sort.Slice(targets, func(i, j int) bool {
		return targets[i].AgentID < targets[j].AgentID
	})
	return targets
}

// runBatch runs fn concurrently (semaphore-throttled), writing results in target order.
func runBatch(targets []*agent.AgentInfo, fn func(*agent.AgentInfo) (bool, string)) BatchSummary {
	summary := BatchSummary{
		Total:   len(targets),
		Results: make([]BatchAgentResult, len(targets)),
	}
	if len(targets) == 0 {
		return summary
	}

	sem := make(chan struct{}, maxBatchConcurrency)
	var wg sync.WaitGroup
	for i, target := range targets {
		wg.Add(1)
		go func(idx int, info *agent.AgentInfo) {
			defer wg.Done()
			sem <- struct{}{}
			defer func() { <-sem }()
			ok, errMsg := fn(info)
			// Each goroutine writes only its own index; summary counts are computed after Wait
			summary.Results[idx] = BatchAgentResult{AgentID: info.AgentID, Success: ok, Error: errMsg}
		}(i, target)
	}
	wg.Wait()
	for _, r := range summary.Results {
		if r.Success {
			summary.Succeeded++
		} else {
			summary.Failed++
		}
	}
	return summary
}

// commandErrorText normalizes per-agent failure text: connection error → resp["error"] → resp["message"] → fallback.
func commandErrorText(resp map[string]any, err error) string {
	if err != nil {
		return err.Error()
	}
	if text, ok := resp["error"].(string); ok && text != "" {
		return text
	}
	if text, ok := resp["message"].(string); ok && text != "" {
		return text
	}
	return "agent command failed"
}

// HandleBatchRunScript batch run script
// @Summary      Batch run script
// @Description  Concurrently dispatches run_script to multiple agents selected by selector (union of agentIds/tags).
// @Description  The script path is resolved server-side first (invalid paths return 400 and nothing is dispatched). Partial failure is not an
// @Description  overall failure: always HTTP 200, per-agent results are flagged in results (offline agents recorded as "agent offline").
// @Tags         scripts
// @Produce      json
// @Security     BearerAuth
// @Param        request body BatchRunScriptRequest true "selector + script path"
// @Success      200  {object}  BatchSummaryResponse
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /agents/batch/run-script [post]
func (h *BatchHandler) HandleBatchRunScript(c *gin.Context) {
	var req BatchRunScriptRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}
	ids, tagList, err := parseBatchSelector(req.AgentIDs, req.Tags)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	// Resolve once before fan-out; an invalid path means zero dispatches
	scriptPath, err := h.store.Resolve(req.Path)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	targets := h.resolveTargets(ids, tagList)

	var summary BatchSummary
	if len(targets) > 0 {
		// Read the script content and dispatch it inline, consistent with single-agent HandleRun
		// (docs/android-agent-design.md §3.2): agents without a server filesystem, such as Android,
		// rely on the content field; the desktop runtime ignores content and keeps using path.
		// With zero targets, no file is read and nothing is dispatched.
		content, err := scripts.ReadInline(scriptPath)
		if err != nil {
			if errors.Is(err, scripts.ErrScriptTooLarge) {
				c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
			} else {
				c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "read script: " + err.Error()})
			}
			return
		}
		payload := map[string]any{
			"path":          scriptPath,
			"content":       string(content),
			"contentSha256": scripts.Sha256Of(content),
		}
		if lang := scripts.LanguageOf(scriptPath); lang != "" {
			payload["language"] = lang
		}

		summary = runBatch(targets, func(info *agent.AgentInfo) (bool, string) {
			if info.Client == nil || info.Status != agent.StatusOnline {
				return false, "agent offline"
			}
			resp, err := info.Client.SendCommandWithTimeout("run_script", payload, 30*time.Second)
			if err != nil {
				return false, err.Error()
			}
			if success, ok := resp["success"].(bool); ok && !success {
				return false, commandErrorText(resp, nil)
			}
			return true, ""
		})
	}

	// Execution records (ADR: Execution as the Platform Core Object): batch has fan-out semantics,
	// following the "DB writes execute serially after fan-out" discipline — runBatch results carry
	// per-agent (AgentID, Success, Error) in target order, and persistence runs serially from that.
	// Offline agents were never dispatched and get no row (matching single-shot HandleRun, which
	// also skips the row when selectAgent fails).
	startedAt := time.Now()
	for _, r := range summary.Results {
		if r.Error == "agent offline" {
			continue
		}
		status := models.ExecutionSucceeded
		result := map[string]any{"status": "succeeded"}
		if !r.Success {
			status = models.ExecutionFailed
			result = map[string]any{"status": "failed", "error": r.Error}
		}
		resultJSON, _ := json.Marshal(result)
		finishedAt := time.Now()
		h.db.Create(&models.Execution{
			ExecutionID: newExecutionID(),
			AgentID:     r.AgentID,
			ScriptPath:  scriptPath,
			Status:      status,
			StartedAt:   &startedAt,
			FinishedAt:  &finishedAt,
			TimeoutSec:  30,
			Result:      string(resultJSON),
			Artifacts:   "[]",
		})
	}

	// DB writes execute serially after fan-out
	if summary.Succeeded > 0 {
		h.db.Model(&models.Script{}).Where("path = ?", scripts.DisplayPath(h.store.Root(), scriptPath)).Updates(map[string]any{
			"is_running": true,
			"status":     "running",
		})
	}
	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "script.batch_run", req.Path, batchAuditMeta(ids, tagList, summary))

	c.JSON(http.StatusOK, gin.H{"success": true, "data": summary})
}

// HandleBatchStopScript batch stop script
// @Summary      Batch stop script
// @Description  Concurrently dispatches stop_script to multiple agents by selector, with the same semantics as batch run script
// @Tags         scripts
// @Produce      json
// @Security     BearerAuth
// @Param        request body BatchStopScriptRequest true "selector + execution ID"
// @Success      200  {object}  BatchSummaryResponse
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /agents/batch/stop-script [post]
func (h *BatchHandler) HandleBatchStopScript(c *gin.Context) {
	var req BatchStopScriptRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}
	ids, tagList, err := parseBatchSelector(req.AgentIDs, req.Tags)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	targets := h.resolveTargets(ids, tagList)
	summary := runBatch(targets, func(info *agent.AgentInfo) (bool, string) {
		if info.Client == nil || info.Status != agent.StatusOnline {
			return false, "agent offline"
		}
		_, err := info.Client.SendCommandWithTimeout("stop_script", map[string]any{
			"script_id": req.ExecutionID,
		}, 10*time.Second)
		if err != nil {
			return false, err.Error()
		}
		return true, ""
	})

	if summary.Succeeded > 0 {
		h.db.Model(&models.Script{}).Where("name = ?", req.ExecutionID).Updates(map[string]any{
			"is_running": false,
			"status":     "stopped",
		})
	}
	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "script.batch_stop", req.ExecutionID, batchAuditMeta(ids, tagList, summary))

	c.JSON(http.StatusOK, gin.H{"success": true, "data": summary})
}

// HandleBatchTrigger batch trigger dispatch
// @Summary      Batch trigger dispatch
// @Description  Concurrently dispatches trigger.add to multiple agents by selector, with config fields exactly identical to the
// @Description  single-agent POST /api/agents/:agentId/triggers (name required)
// @Tags         agents
// @Produce      json
// @Security     BearerAuth
// @Param        request body BatchTriggerRequest true "selector + trigger config"
// @Success      200  {object}  BatchSummaryResponse
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /agents/batch/trigger [post]
func (h *BatchHandler) HandleBatchTrigger(c *gin.Context) {
	var req BatchTriggerRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}
	ids, tagList, err := parseBatchSelector(req.AgentIDs, req.Tags)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}
	if strings.TrimSpace(req.Name) == "" {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "trigger name is required"})
		return
	}
	config := req.TriggerConfigRequest.toMap()

	targets := h.resolveTargets(ids, tagList)
	summary := runBatch(targets, func(info *agent.AgentInfo) (bool, string) {
		if info.Client == nil || info.Status != agent.StatusOnline {
			return false, "agent offline"
		}
		resp, err := info.Client.SendCommandWithTimeout("trigger.add", map[string]any{
			"config": config,
		}, 10*time.Second)
		if err != nil {
			return false, err.Error()
		}
		if success, ok := resp["success"].(bool); ok && !success {
			return false, commandErrorText(resp, nil)
		}
		return true, ""
	})

	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "agent.batch_trigger_add", req.Name, batchAuditMeta(ids, tagList, summary))

	c.JSON(http.StatusOK, gin.H{"success": true, "data": summary})
}

// batchAuditMeta batch audit meta: selector + result summary + matched targets.
func batchAuditMeta(ids, tags []string, summary BatchSummary) map[string]any {
	matched := make([]string, 0, len(summary.Results))
	for _, r := range summary.Results {
		matched = append(matched, r.AgentID)
	}
	return map[string]any{
		"selector_agent_ids": ids,
		"selector_tags":      tags,
		"total":              summary.Total,
		"succeeded":          summary.Succeeded,
		"failed":             summary.Failed,
		"matched_agent_ids":  matched,
	}
}
