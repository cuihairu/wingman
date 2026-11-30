package handlers

import (
	"encoding/json"
	"errors"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/scripts"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// maxInlineScriptSize and scriptLanguage are consolidated in internal/scripts
// (shared with the workflow engine); see scripts.MaxInlineScriptSize /
// scripts.ReadInline / scripts.LanguageOf.

type ScriptHandler struct {
	db       *gorm.DB
	registry *agent.Registry
	store    scripts.Store
}

func NewScriptHandler(db *gorm.DB, scriptsDir string, registry *agent.Registry) *ScriptHandler {
	return &ScriptHandler{
		db:       db,
		registry: registry,
		store:    scripts.NewStore(scriptsDir),
	}
}

// CreateScriptRequest is the script creation request body.
type CreateScriptRequest struct {
	// Script name (.lua is appended automatically if no extension is given; path traversal characters are rejected).
	Name        string `json:"name" binding:"required" example:"demo"`
	Description string `json:"description" example:"sample health monitoring script"`
}

// ScriptPathRequest is the script path request body (shared by delete and read-content).
type ScriptPathRequest struct {
	// Script path relative to the scripts directory.
	Path string `json:"path" binding:"required" example:"demo.lua"`
}

// SaveScriptRequest is the save-script-content request body.
type SaveScriptRequest struct {
	// Script path relative to the scripts directory.
	Path string `json:"path" binding:"required" example:"demo.lua"`
	// Full script source (Lua code).
	Content string `json:"content" binding:"required" example:"function main() print(\"hi\") end"`
}

// RunScriptRequest is the run-script request body.
type RunScriptRequest struct {
	// Script path relative to the scripts directory.
	Path string `json:"path" binding:"required" example:"demo.lua"`
	// Target agent ID (if omitted, the first online agent is selected).
	AgentID string `json:"agentId" example:"agent-001"`
}

// StopScriptRequest is the stop-script request body.
type StopScriptRequest struct {
	// Execution ID (script name, executionId in the run response).
	ExecutionID string `json:"executionId" binding:"required" example:"demo"`
	// Target agent ID (if omitted, the first online agent is selected).
	AgentID string `json:"agentId" example:"agent-001"`
}

// QueryLogsRequest is the execution-log query request body.
type QueryLogsRequest struct {
	// Execution ID (script name).
	ExecutionID string `json:"executionId" binding:"required" example:"demo"`
	// Pagination offset (0-based).
	Offset int `json:"offset" example:"0"`
	// Page size (1-500, default 100).
	Limit int `json:"limit" example:"100"`
}

// LogEntry is a single execution log entry.
type LogEntry struct {
	// Millisecond timestamp.
	Timestamp int64 `json:"timestamp" example:"1712937600000"`
	// Log level (info/warn/error).
	Level string `json:"level" example:"info"`
	// Log message.
	Message string `json:"message" example:"script started"`
}

// ListScriptsResponse is the script list response.
type ListScriptsResponse struct {
	Success bool            `json:"success" example:"true"`
	Data    []models.Script `json:"data"`
}

// CreateScriptResponse is the script creation response.
type CreateScriptResponse struct {
	Success bool          `json:"success" example:"true"`
	Data    models.Script `json:"data"`
}

// RunScriptData is the run-script response payload.
type RunScriptData struct {
	// This execution ID (equal to the script name, used when stopping).
	ExecutionID string `json:"executionId" example:"demo"`
	// Raw response from the agent channel (command result data).
	Agent map[string]any `json:"agent"`
}

// RunScriptResponse is the run-script response.
type RunScriptResponse struct {
	Success bool          `json:"success" example:"true"`
	Data    RunScriptData `json:"data"`
}

// LogListResponse is the execution log response.
type LogListResponse struct {
	Success bool       `json:"success" example:"true"`
	Data    []LogEntry `json:"data"`
}

// SuccessResponse is the generic success response (no data payload).
type SuccessResponse struct {
	Success bool `json:"success" example:"true"`
}

func selectAgent(registry *agent.Registry, agentID string) *agent.AgentInfo {
	agents := registry.List()

	if agentID != "" {
		for _, current := range agents {
			if current.AgentID == agentID && current.Status == agent.StatusOnline && current.Client != nil {
				return current
			}
		}
		return nil
	}

	for _, current := range agents {
		if current.Status == agent.StatusOnline && current.Client != nil {
			return current
		}
	}

	return nil
}

// HandleList lists scripts.
// @Summary      Script list
// @Description  Returns all scripts registered in the DB (name/path/description/run status); also registered at /api/v1/scripts. Readable by any logged-in user (/api path); the /api/v1 path requires the admin role
// @Tags         scripts
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  ListScriptsResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /scripts [get]
// @Router       /v1/scripts [get]
func (h *ScriptHandler) HandleList(c *gin.Context) {
	var list []models.Script
	h.db.Find(&list)

	// Script versioning (146) lazy backfill: rows with an empty sha256 are filled
	// from the current file content and persisted (the read-only endpoint backfills
	// opportunistically; read failures skip the row — the file may have been deleted
	// externally).
	for i := range list {
		if list[i].Sha256 != "" {
			continue
		}
		path, err := h.store.Resolve(list[i].Path)
		if err != nil {
			continue
		}
		content, err := os.ReadFile(path)
		if err != nil {
			continue
		}
		sum := scripts.Sha256Of(content)
		if err := h.db.Model(&models.Script{}).Where("id = ?", list[i].ID).
			Update("sha256", sum).Error; err != nil {
			continue
		}
		list[i].Sha256 = sum
	}

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data":    list,
	})
}

// HandleCreate creates a script.
// @Summary      Create a script
// @Description  Generates a Lua template file from name and writes a DB record; the name is checked for path traversal/null bytes/length; requires scripts:edit permission (/api/v1 path requires the admin role)
// @Tags         scripts
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  CreateScriptRequest  true  "Script metadata"
// @Success      200  {object}  CreateScriptResponse
// @Failure      400  {object}  ErrorResponse "Invalid name (path traversal/null bytes/too long) or malformed request body"
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      500  {object}  ErrorResponse "Failed to write template file"
// @Router       /scripts [post]
// @Router       /v1/scripts [post]
func (h *ScriptHandler) HandleCreate(c *gin.Context) {
	var req CreateScriptRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	trimmedName := strings.TrimSpace(req.Name)
	if trimmedName == "" {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid script name"})
		return
	}
	if strings.Contains(trimmedName, "..") || strings.Contains(trimmedName, "/") || strings.Contains(trimmedName, "\\") {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid script name: path traversal characters not allowed"})
		return
	}
	if strings.Contains(trimmedName, "\x00") {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid script name: null bytes not allowed"})
		return
	}
	if len(trimmedName) > 255 {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid script name: name too long (max 255 characters)"})
		return
	}

	// filepath.Base never returns an empty string for non-empty input (and
	// trimmedName has already passed non-empty/separator checks, so it contains no
	// path separators), so no further empty-name check after Base is needed.
	name := filepath.Base(trimmedName)
	if filepath.Ext(name) == "" {
		name += ".lua"
	}

	scriptPath, err := h.store.Resolve(name)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	content := "-- " + name + "\n-- " + req.Description + "\n\nfunction main()\n\tprint(\"Hello, Wingman!\")\nend\n\nmain()\n"
	if err := os.MkdirAll(filepath.Dir(scriptPath), 0755); err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": err.Error()})
		return
	}
	if err := os.WriteFile(scriptPath, []byte(content), 0644); err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": err.Error()})
		return
	}

	script := models.Script{
		Name:        strings.TrimSuffix(name, filepath.Ext(name)),
		Path:        scripts.DisplayPath(h.store.Root(), scriptPath),
		Description: req.Description,
		Sha256:      scripts.Sha256Of([]byte(content)),
	}
	h.db.Create(&script)

	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "script.create", script.Path, map[string]any{
		"script_name": script.Name,
		"script_path": script.Path,
		"ip":          c.ClientIP(),
	})

	c.JSON(http.StatusOK, gin.H{"success": true, "data": script})
}

// HandleDelete deletes a script.
// @Summary      Delete a script
// @Description  Deletes the script file and DB record by path; available as DELETE /scripts and POST /scripts/delete (the /api/v1 path is DELETE /api/v1/scripts); requires scripts:edit permission
// @Tags         scripts
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  ScriptPathRequest  true  "Script path"
// @Success      200  {object}  SuccessResponse
// @Failure      400  {object}  ErrorResponse "Invalid path or path escapes the scripts directory"
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      500  {object}  ErrorResponse "Failed to delete file"
// @Router       /scripts [delete]
// @Router       /v1/scripts [delete]
// @Router       /scripts/delete [post]
func (h *ScriptHandler) HandleDelete(c *gin.Context) {
	var req ScriptPathRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	scriptPath, err := h.store.Resolve(req.Path)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}
	if err := os.Remove(scriptPath); err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": err.Error()})
		return
	}

	targetPath := scripts.DisplayPath(h.store.Root(), scriptPath)
	h.db.Where("path = ?", targetPath).Delete(&models.Script{})

	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "script.delete", targetPath, map[string]any{
		"script_path": targetPath,
		"ip":          c.ClientIP(),
	})

	c.JSON(http.StatusOK, gin.H{"success": true})
}

// HandleGetContent reads script content.
// @Summary      Read script content
// @Description  Returns the full script source by path (the path is validated by the store and must not escape the scripts directory); readable by any logged-in user
// @Tags         scripts
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  ScriptPathRequest  true  "Script path"
// @Success      200  {object}  map[string]interface{} "data is the full script source string"
// @Failure      400  {object}  ErrorResponse "Invalid path or path escapes the scripts directory"
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      500  {object}  ErrorResponse "Failed to read file"
// @Router       /scripts/content [post]
// @Router       /v1/scripts/content [post]
func (h *ScriptHandler) HandleGetContent(c *gin.Context) {
	var req ScriptPathRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	scriptPath, err := h.store.Resolve(req.Path)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}
	content, err := os.ReadFile(scriptPath)
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": err.Error()})
		return
	}

	c.JSON(http.StatusOK, gin.H{"success": true, "data": string(content)})
}

// HandleSave saves script content.
// @Summary      Save script content
// @Description  Overwrites the script file (path validated by the store); requires scripts:edit permission
// @Tags         scripts
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  SaveScriptRequest  true  "Script path and content"
// @Success      200  {object}  SuccessResponse
// @Failure      400  {object}  ErrorResponse "Invalid path or malformed request body"
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      500  {object}  ErrorResponse "Failed to write file"
// @Router       /scripts/save [post]
// @Router       /v1/scripts/save [post]
func (h *ScriptHandler) HandleSave(c *gin.Context) {
	var req SaveScriptRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	scriptPath, err := h.store.Resolve(req.Path)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}
	if err := os.WriteFile(scriptPath, []byte(req.Content), 0644); err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": err.Error()})
		return
	}

	// Script versioning (146): a content change is a version change — update the
	// version fingerprint on registered rows; unregistered files (no DB row) are
	// skipped and lazily backfilled by the list endpoint.
	displayPath := scripts.DisplayPath(h.store.Root(), scriptPath)
	h.db.Model(&models.Script{}).Where("path = ?", displayPath).
		Update("sha256", scripts.Sha256Of([]byte(req.Content)))

	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "script.save", req.Path, map[string]any{
		"script_path": req.Path,
		"ip":          c.ClientIP(),
	})

	c.JSON(http.StatusOK, gin.H{"success": true})
}

// HandleRun runs a script.
// @Summary      Run a script
// @Description  Sends run_script via the agent channel (30s timeout), marks the script as running, and writes an audit log; requires scripts:run permission
// @Tags         scripts
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  RunScriptRequest  true  "Script and target agent"
// @Success      200  {object}  RunScriptResponse
// @Failure      400  {object}  ErrorResponse "Invalid path or malformed request body"
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      502  {object}  ErrorResponse "Agent offline or command execution failed"
// @Router       /scripts/run [post]
// @Router       /v1/scripts/run [post]
func (h *ScriptHandler) HandleRun(c *gin.Context) {
	var req RunScriptRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	scriptPath, err := h.store.Resolve(req.Path)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	onlineAgent := selectAgent(h.registry, req.AgentID)
	if onlineAgent == nil {
		if req.AgentID != "" {
			c.JSON(http.StatusBadGateway, gin.H{"success": false, "error": "specified agent not found or not online"})
		} else {
			c.JSON(http.StatusBadGateway, gin.H{"success": false, "error": "no available agent"})
		}
		return
	}

	// Read the script content and send it inline: agents without a server filesystem
	// (such as Android) rely on the content field for execution; the desktop runtime
	// ignores content and keeps using path for backward compatibility.
	// See docs/android-agent-design.md §3.2.
	content, err := scripts.ReadInline(scriptPath)
	if err != nil {
		if errors.Is(err, scripts.ErrScriptTooLarge) {
			c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		} else {
			c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "read script: " + err.Error()})
		}
		return
	}

	contentSha256 := scripts.Sha256Of(content)
	payload := map[string]any{
		"path":          scriptPath,
		"content":       string(content),
		"contentSha256": contentSha256,
	}
	if lang := scripts.LanguageOf(scriptPath); lang != "" {
		payload["language"] = lang
	}

	// Execution record (ADR: Execution as the Platform Core Object): write the initial
	// running state before dispatch, and the terminal state via finishExecution after
	// the command returns. The server is the single source of truth and executionId is
	// the unique key of the execution record; the response still returns scriptName
	// (in the executionId field) for backward compatibility. A record failure does not
	// block dispatch — only audit traceability is lost, execution itself is unaffected.
	now := time.Now()
	exec := models.Execution{
		ExecutionID:  newExecutionID(),
		AgentID:      onlineAgent.AgentID,
		ScriptPath:   scriptPath,
		ScriptSha256: contentSha256,
		Status:       models.ExecutionRunning,
		StartedAt:    &now,
		TimeoutSec:   30,
		Artifacts:    "[]",
	}
	if err := h.db.Create(&exec).Error; err != nil {
		log.Printf("[Script] Failed to persist execution record for %s: %v", scriptPath, err)
	}

	resp, err := onlineAgent.Client.SendCommandWithTimeout("run_script", payload, 30*time.Second)
	if err != nil {
		h.finishExecution(exec.ID, models.ExecutionFailed, err.Error(), nil)
		c.JSON(http.StatusBadGateway, gin.H{"success": false, "error": err.Error()})
		return
	}
	if success, ok := resp["success"].(bool); ok && !success {
		errText, _ := resp["error"].(string)
		if errText == "" {
			errText, _ = resp["message"].(string)
		}
		if errText == "" {
			errText = "agent command failed"
		}
		h.finishExecution(exec.ID, models.ExecutionFailed, errText, nil)
		c.JSON(http.StatusBadGateway, gin.H{"success": false, "error": errText})
		return
	}
	h.finishExecution(exec.ID, models.ExecutionSucceeded, "", resp)

	scriptName := strings.TrimSuffix(filepath.Base(scriptPath), filepath.Ext(scriptPath))
	h.db.Model(&models.Script{}).Where("path = ?", scripts.DisplayPath(h.store.Root(), scriptPath)).Updates(map[string]any{
		"is_running": true,
		"status":     "running",
	})

	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "script.run", req.Path, map[string]any{
		"script_path":  req.Path,
		"agent_id":     onlineAgent.AgentID,
		"execution_id": scriptName, // legacy semantics (script name); see executionId for the new canonical key
		"executionId":  exec.ExecutionID,
		"ip":           c.ClientIP(),
	})

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data": gin.H{
			"executionId": scriptName,
			"agent":       resp,
		},
	})
}

// finishExecution writes the terminal Execution state (succeeded/failed), with
// Result as a JSON summary (agent response on success, error text on failure). Other
// terminal states such as timeout/cancelled are decided by the upper-layer command
// timeout path; v1 synchronous dispatch only reaches failed. If the record does not
// exist (Create failed and left id empty), the Where clause matches no rows and the
// update is silently skipped.
func (h *ScriptHandler) finishExecution(id uint, status models.ExecutionStatus, errText string, resp map[string]any) {
	now := time.Now()
	result := map[string]any{"status": string(status)}
	switch {
	case resp != nil:
		result["response"] = resp
	case errText != "":
		result["error"] = errText
	}
	payload, _ := json.Marshal(result)
	h.db.Model(&models.Execution{}).Where("id = ?", id).Updates(map[string]any{
		"status":      string(status),
		"finished_at": &now,
		"result":      string(payload),
	})
}

// HandleStop stops a script.
// @Summary      Stop a script
// @Description  Sends stop_script via the agent channel (10s timeout), marks the script as stopped, and writes an audit log; requires scripts:run permission
// @Tags         scripts
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  StopScriptRequest  true  "Execution ID and target agent"
// @Success      200  {object}  SuccessResponse
// @Failure      400  {object}  ErrorResponse "Malformed request body"
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      502  {object}  ErrorResponse "Agent offline or command execution failed"
// @Router       /scripts/stop [post]
// @Router       /v1/scripts/stop [post]
func (h *ScriptHandler) HandleStop(c *gin.Context) {
	var req StopScriptRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	onlineAgent := selectAgent(h.registry, req.AgentID)
	if onlineAgent == nil {
		if req.AgentID != "" {
			c.JSON(http.StatusBadGateway, gin.H{"success": false, "error": "specified agent not found or not online"})
		} else {
			c.JSON(http.StatusBadGateway, gin.H{"success": false, "error": "no available agent"})
		}
		return
	}

	if _, err := onlineAgent.Client.SendCommandWithTimeout("stop_script", map[string]any{
		"script_id": req.ExecutionID,
	}, 10*time.Second); err != nil {
		c.JSON(http.StatusBadGateway, gin.H{"success": false, "error": err.Error()})
		return
	}

	h.db.Model(&models.Script{}).Where("name = ?", req.ExecutionID).Updates(map[string]any{
		"is_running": false,
		"status":     "stopped",
	})

	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "script.stop", req.ExecutionID, map[string]any{
		"execution_id": req.ExecutionID,
		"agent_id":     onlineAgent.AgentID,
		"ip":           c.ClientIP(),
	})

	c.JSON(http.StatusOK, gin.H{"success": true})
}

// HandleLogs queries execution logs.
// @Summary      Script execution logs
// @Description  Reads persisted logs for an execution with pagination (offset/limit, limit 1-500 default 100, ordered by id ascending); requires scripts:run permission
// @Tags         scripts
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  QueryLogsRequest  true  "Execution ID and pagination"
// @Success      200  {object}  LogListResponse
// @Failure      400  {object}  ErrorResponse "Malformed request body"
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /scripts/logs [post]
// @Router       /v1/scripts/logs [post]
func (h *ScriptHandler) HandleLogs(c *gin.Context) {
	var req QueryLogsRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	if req.Limit <= 0 || req.Limit > 500 {
		req.Limit = 100
	}

	var logs []models.ExecutionLog
	query := h.db.Where("script_id = ?", req.ExecutionID).Order("id ASC")
	if req.Offset > 0 {
		query = query.Offset(req.Offset)
	}
	query.Limit(req.Limit).Find(&logs)

	data := make([]gin.H, 0, len(logs))
	for _, item := range logs {
		data = append(data, gin.H{
			"timestamp": item.CreatedAt.UnixMilli(),
			"level":     item.Level,
			"message":   item.Output,
		})
	}

	c.JSON(http.StatusOK, gin.H{"success": true, "data": data})
}
