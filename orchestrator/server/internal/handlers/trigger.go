package handlers

import (
	"encoding/json"
	"net/http"
	"strconv"
	"strings"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// TriggerConfigRequest trigger config request body.
// Fields align with the runtime TriggerConfig contract
// (lib/wingman/src/rpc/handlers/trigger_handler.cpp applyTriggerConfigJson);
// pointer fields distinguish "not provided" from "explicit false/0" (updates use partial-field semantics).
type TriggerConfigRequest struct {
	// trigger name (required on create; runtime default is Unnamed Trigger)
	Name     string `json:"name" example:"hp-watch"`
	Enabled  *bool  `json:"enabled,omitempty" example:"true"`
	OneShot  *bool  `json:"oneShot,omitempty" example:"false"`
	Cooldown *int   `json:"cooldown,omitempty" example:"3000"`
	// condition trigger condition (11 types: ColorFound/ColorLost/ImageFound/ImageLost/
	// WindowOpened/WindowClosed/ProcessStarted/ProcessStopped/TimeElapsed/
	// HotkeyPressed/PixelChanged)
	Condition *TriggerConditionRequest `json:"condition,omitempty"`
	// actions trigger action sequence (RunScript/Click/KeyPress/Type/StopScript/
	// PauseScript/ShowMessage/PlayAudio/Log/Delay)
	Actions []TriggerActionRequest `json:"actions,omitempty"`
}

// TriggerConditionRequest trigger condition (value semantics vary by type:
// color #rrggbb / image path / window title / process name / milliseconds / key name)
type TriggerConditionRequest struct {
	Type      string                `json:"type" example:"ColorFound"`
	Value     string                `json:"value,omitempty" example:"#ff0000"`
	Tolerance *int                  `json:"tolerance,omitempty" example:"10"`
	Interval  *int                  `json:"interval,omitempty" example:"1000"`
	Enabled   *bool                 `json:"enabled,omitempty" example:"true"`
	Region    *TriggerRegionRequest `json:"region,omitempty"`
}

// TriggerRegionRequest pixel detection region (absolute screen coordinates)
type TriggerRegionRequest struct {
	X      int `json:"x,omitempty" example:"100"`
	Y      int `json:"y,omitempty" example:"200"`
	Width  int `json:"width,omitempty" example:"50"`
	Height int `json:"height,omitempty" example:"50"`
}

// TriggerActionRequest trigger action (value semantics vary by type: script path/key/text/message/audio path)
type TriggerActionRequest struct {
	Type  string `json:"type" example:"RunScript"`
	Value string `json:"value,omitempty" example:"heal.lua"`
	X     int    `json:"x,omitempty" example:"0"`
	Y     int    `json:"y,omitempty" example:"0"`
	Delay int    `json:"delay,omitempty" example:"500"`
}

// TriggerToggleRequest toggle-trigger-enabled-state request body
type TriggerToggleRequest struct {
	// trigger ID assigned by the runtime (numeric string returned by trigger.list)
	ID string `json:"id" binding:"required" example:"42"`
}

// toJSONMap round-trips any value through JSON into a generic map (preserving omitempty semantics).
// Returns an empty map when serialization fails (value contains chan/func or other unmarshalable types)
// or deserialization fails (value is valid JSON that is not an object, e.g. a string/number).
// Package-level so tests can construct invalid values directly to cover the error branches.
func toJSONMap(v any) map[string]any {
	raw, err := json.Marshal(v)
	if err != nil {
		return map[string]any{}
	}
	var out map[string]any
	if err := json.Unmarshal(raw, &out); err != nil {
		return map[string]any{}
	}
	return out
}

// toMap converts the request body into a generic map (via a JSON round trip, preserving omitempty
// semantics; unset pointer fields do not appear in the config passed through to the runtime).
func (r *TriggerConfigRequest) toMap() map[string]any {
	return toJSONMap(r)
}

// TriggerHandler trigger handler: passes the runtime's local IPC trigger.* capabilities
// through the agent channel to the Dashboard (Dispatcher Reuse).
type TriggerHandler struct {
	registry *agent.Registry
	db       *gorm.DB
}

// NewTriggerHandler creates a trigger handler
func NewTriggerHandler(registry *agent.Registry, db *gorm.DB) *TriggerHandler {
	return &TriggerHandler{
		registry: registry,
		db:       db,
	}
}

// dispatch sends a trigger command to the specified agent and unifies error semantics:
// agent offline → 502 agent not connected; command failure/timeout → 502 passthrough of error details;
// runtime explicitly reports not found (trigger does not exist) → 404.
// Returns (runtime response, whether to continue); when false, the response has already been written.
func (h *TriggerHandler) dispatch(c *gin.Context, method string, payload map[string]any, timeout time.Duration) (map[string]any, bool) {
	agentID := c.Param("agentId")

	onlineAgent := selectAgent(h.registry, agentID)
	if onlineAgent == nil {
		if agentID != "" {
			c.JSON(http.StatusBadGateway, gin.H{
				"success": false,
				"error":   "agent not connected: " + agentID,
			})
		} else {
			c.JSON(http.StatusBadGateway, gin.H{"success": false, "error": "no available agent"})
		}
		return nil, false
	}

	resp, err := onlineAgent.Client.SendCommandWithTimeout(method, payload, timeout)
	if err != nil {
		c.JSON(http.StatusBadGateway, gin.H{
			"success": false,
			"error":   "trigger command failed: " + err.Error(),
		})
		return nil, false
	}
	if success, ok := resp["success"].(bool); ok && !success {
		errText, _ := resp["error"].(string)
		if errText == "" {
			errText, _ = resp["message"].(string)
		}
		if errText == "" {
			errText = "trigger command failed"
		}
		status := http.StatusBadGateway
		if strings.Contains(strings.ToLower(errText), "not found") {
			status = http.StatusNotFound
		}
		c.JSON(status, gin.H{"success": false, "error": errText})
		return nil, false
	}
	return resp, true
}

// HandleList get the trigger list for the specified agent
// @Summary      Agent trigger list
// @Description  Reads runtime TriggerManager's trigger.list through the agent channel; readable by any logged-in user
// @Tags         agents
// @Produce      json
// @Security     BearerAuth
// @Param        agentId  path  string  true  "Agent ID"  example(agent-001)
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Failure      502  {object}  ErrorResponse
// @Router       /agents/{agentId}/triggers [get]
func (h *TriggerHandler) HandleList(c *gin.Context) {
	agentID := c.Param("agentId")

	resp, ok := h.dispatch(c, "trigger.list", nil, 10*time.Second)
	if !ok {
		return
	}

	data, _ := resp["data"].(map[string]any)
	triggers, _ := data["triggers"].([]any)
	if triggers == nil {
		triggers = []any{}
	}

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data":    triggers,
		"agentId": agentID,
	})
}

// HandleToggle toggle a trigger's enabled state
// @Summary      Toggle Agent trigger enabled state
// @Description  Dispatches trigger.toggle through the agent channel (flips enabled↔disabled); requires agents:manage permission
// @Tags         agents
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        agentId  path  string  true  "Agent ID"  example(agent-001)
// @Param        request  body  TriggerToggleRequest  true  "trigger ID"
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      404  {object}  ErrorResponse
// @Failure      502  {object}  ErrorResponse
// @Router       /agents/{agentId}/triggers/toggle [post]
func (h *TriggerHandler) HandleToggle(c *gin.Context) {
	agentID := c.Param("agentId")

	var req TriggerToggleRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "trigger id required"})
		return
	}

	resp, ok := h.dispatch(c, "trigger.toggle", map[string]any{
		"id": req.ID,
	}, 10*time.Second)
	if !ok {
		return
	}

	data, _ := resp["data"].(map[string]any)
	enabled, _ := data["enabled"].(bool)

	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "agent.trigger_toggle", agentID, map[string]any{
		"agent_id":   agentID,
		"trigger_id": req.ID,
		"enabled":    enabled,
		"ip":         c.ClientIP(),
	})

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data": gin.H{
			"id":      req.ID,
			"enabled": enabled,
		},
	})
}

// HandleCreate create a trigger on the specified agent
// @Summary      Create Agent trigger
// @Description  Dispatches trigger.add through the agent channel (Dispatcher Reuse, config passed through to runtime TriggerManager); requires agents:manage permission
// @Tags         agents
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        agentId  path  string  true  "Agent ID"  example(agent-001)
// @Param        request  body  TriggerConfigRequest  true  "trigger config (name required)"
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      502  {object}  ErrorResponse
// @Router       /agents/{agentId}/triggers [post]
func (h *TriggerHandler) HandleCreate(c *gin.Context) {
	agentID := c.Param("agentId")

	var req TriggerConfigRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "trigger config required"})
		return
	}
	if strings.TrimSpace(req.Name) == "" {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "trigger name is required"})
		return
	}

	resp, ok := h.dispatch(c, "trigger.add", map[string]any{"config": req.toMap()}, 10*time.Second)
	if !ok {
		return
	}

	data, _ := resp["data"].(map[string]any)
	triggerID, _ := data["id"].(string)

	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "agent.trigger_create", agentID, map[string]any{
		"agent_id":   agentID,
		"trigger_id": triggerID,
		"name":       req.Name,
		"ip":         c.ClientIP(),
	})

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data":    gin.H{"id": triggerID, "name": req.Name},
	})
}

// HandleUpdate update a trigger config on the specified agent
// @Summary      Update Agent trigger
// @Description  Dispatches trigger.update through the agent channel (partial-field update; omitted fields keep their original values); requires agents:manage permission
// @Tags         agents
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        agentId    path  string  true  "Agent ID"  example(agent-001)
// @Param        triggerId  path  int     true  "trigger ID"  example(42)
// @Param        request    body  TriggerConfigRequest  true  "trigger config (partial fields)"
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      404  {object}  ErrorResponse
// @Failure      502  {object}  ErrorResponse
// @Router       /agents/{agentId}/triggers/{triggerId} [put]
func (h *TriggerHandler) HandleUpdate(c *gin.Context) {
	agentID := c.Param("agentId")
	triggerID := c.Param("triggerId")

	if _, err := strconv.ParseUint(triggerID, 10, 64); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid trigger id"})
		return
	}

	var req TriggerConfigRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "trigger config required"})
		return
	}

	_, ok := h.dispatch(c, "trigger.update", map[string]any{
		"id":     triggerID,
		"config": req.toMap(),
	}, 10*time.Second)
	if !ok {
		return
	}

	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "agent.trigger_update", agentID, map[string]any{
		"agent_id":   agentID,
		"trigger_id": triggerID,
		"changes":    req.toMap(),
		"ip":         c.ClientIP(),
	})

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data":    gin.H{"id": triggerID},
	})
}

// HandleRemove delete a trigger on the specified agent
// @Summary      Delete Agent trigger
// @Description  Dispatches trigger.remove through the agent channel; requires agents:manage permission
// @Tags         agents
// @Produce      json
// @Security     BearerAuth
// @Param        agentId    path  string  true  "Agent ID"  example(agent-001)
// @Param        triggerId  path  int     true  "trigger ID"  example(42)
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      404  {object}  ErrorResponse
// @Failure      502  {object}  ErrorResponse
// @Router       /agents/{agentId}/triggers/{triggerId} [delete]
func (h *TriggerHandler) HandleRemove(c *gin.Context) {
	agentID := c.Param("agentId")
	triggerID := c.Param("triggerId")

	if _, err := strconv.ParseUint(triggerID, 10, 64); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid trigger id"})
		return
	}

	_, ok := h.dispatch(c, "trigger.remove", map[string]any{"id": triggerID}, 10*time.Second)
	if !ok {
		return
	}

	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "agent.trigger_remove", agentID, map[string]any{
		"agent_id":   agentID,
		"trigger_id": triggerID,
		"ip":         c.ClientIP(),
	})

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data":    gin.H{"id": triggerID},
	})
}
