package handlers

// Remote file operation audit reporting (design §15.1, second revision). The
// SFTP browser's download/upload actions themselves flow through the guacd
// object stream (the gateway does not parse the content); this handler receives
// the frontend's after-the-fact report and records an audit entry — the
// high-frequency list action is not audited (same policy as the agents list),
// and delete/rename do not exist (Guacamole 1.5.x object streams only support
// get/put; see the §15.1 protocol boundary).
//
// Trust model: reporting is client best-effort, so session/agent/operator are
// always resolved by the server from the ticket ID
// (GuacamoleHandler.ResolveFileOpSession); forged counterparts in the request
// body can only land in the "no session" degraded row and cannot pollute the
// audit chain of an existing session. The ticket is consumed when the WS
// connection is established, but the snapshot survives independently until the
// session closes, so it is always queryable within the reporting window.

import (
	"net/http"
	"strings"
	"unicode/utf8"

	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// fileOpReport is the frontend report payload.
type fileOpReport struct {
	// Ticket is a consumed one-time connection ticket (session lookup key)
	Ticket string `json:"ticket"`
	// Action is the operation: download / upload (list is not audited; receiving it yields 400)
	Action string `json:"action"`
	// Path is the remote absolute path (including the file name; the server only
	// enforces length/readability constraints and does not interpret semantics)
	Path string `json:"path"`
	// Result is "ok" / "fail"
	Result string `json:"result"`
	// SizeBytes is the file size in bytes (optional, reported when the client knows it)
	SizeBytes *int64 `json:"sizeBytes,omitempty"`
	// Attempts is the actual attempt count (>1 when a retry succeeded; 1~5)
	Attempts int `json:"attempts,omitempty"`
	// Error is the final failure reason (optionally reported when result=fail, truncated before storage)
	Error string `json:"error,omitempty"`
}

// RemoteFileOpsHandler handles file operation audit reporting.
type RemoteFileOpsHandler struct {
	db   *gorm.DB
	guac *GuacamoleHandler
}

// NewRemoteFileOpsHandler is the constructor. If db/guac is missing, the route
// layer does not mount this handler.
func NewRemoteFileOpsHandler(db *gorm.DB, guac *GuacamoleHandler) *RemoteFileOpsHandler {
	return &RemoteFileOpsHandler{db: db, guac: guac}
}

// HandleReport receives a file operation report and writes an audit entry.
// Permissions: the route layer requires desktop:view; because upload is a write
// action, aligned with the UI constraint that the upload entry only takes over
// rendering, the handler additionally checks desktop:control inline (upload
// reports from observer sessions always get 403).
//
// @Summary      Report a remote file operation (audit)
// @Description  After-the-fact audit reporting for SFTP browser downloads/uploads; the session/agent/operator are resolved by the server from the ticket, counterparts in the request body are not trusted; list actions are not audited and are rejected outright
// @Tags         remote
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  fileOpReport  true  "operation payload (action: download/upload, result: ok/fail)"
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /remote/file-ops [post]
func (fh *RemoteFileOpsHandler) HandleReport(c *gin.Context) {
	var req fileOpReport
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid request body"})
		return
	}
	req.Action = strings.TrimSpace(req.Action)
	req.Result = strings.TrimSpace(req.Result)
	if req.Action != "download" && req.Action != "upload" {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "action must be download or upload (list is not audited)"})
		return
	}
	if req.Result != "ok" && req.Result != "fail" {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "result must be ok or fail"})
		return
	}
	path := strings.TrimSpace(req.Path)
	if path == "" || !utf8.ValidString(path) || utf8.RuneCountInString(path) > 4096 {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "path is required (<=4096 chars)"})
		return
	}
	if req.SizeBytes != nil && *req.SizeBytes < 0 {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "sizeBytes must be >= 0"})
		return
	}
	if req.Attempts < 0 || req.Attempts > 5 {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "attempts must be 0 (not reported) or within 1..5"})
		return
	}
	// Observer (read-only action reporting) does not require control; upload is
	// a write action, so per the §15.1 permission matrix reports without
	// desktop:control are always rejected — this prevents observers from
	// forging upload audits or probing write permissions through the report
	// channel
	if req.Action == "upload" && !currentActorHasPermission(c, "desktop:control") {
		c.JSON(http.StatusForbidden, gin.H{"success": false, "error": "upload report requires desktop:control permission"})
		return
	}

	kind := "desktop.file_download"
	if req.Action == "upload" {
		kind = "desktop.file_upload"
	}
	meta := map[string]any{
		"action": req.Action,
		"result": req.Result,
	}
	// Server-trusted fields take priority: if the ticket resolves to a session,
	// the snapshot is authoritative; otherwise a degraded row is written
	// (flagged no_session so reports can distinguish genuine reports from
	// unattributable ones — the snapshot survives until the session closes, so
	// unattributable entries basically only occur after a process restart)
	if snap, ok := fh.guac.ResolveFileOpSession(req.Ticket); ok {
		meta["session"] = snap.SessionID
		meta["agent"] = snap.AgentID
		meta["protocol"] = snap.Protocol
		meta["read_only"] = snap.ReadOnly
	} else {
		meta["no_session"] = true
	}
	// Client-reported supplementary fields: retained in both branches (valuable
	// for forensics), but less trustworthy than the fields above
	if req.SizeBytes != nil {
		meta["sizeBytes"] = *req.SizeBytes
	}
	if req.Attempts > 0 {
		meta["attempts"] = req.Attempts
	}
	if req.Error != "" {
		meta["error"] = truncateAuditText(req.Error, 512)
	}
	actor, _ := actorName(c)
	WriteAuditLog(fh.db, actor, kind, path, meta)
	c.JSON(http.StatusOK, gin.H{"success": true})
}

// currentActorHasPermission reports whether the current requester holds the
// given permission code. The admin permissions value is the wildcard ["*"]
// (injected by middleware.PermissionRequired).
func currentActorHasPermission(c *gin.Context, code string) bool {
	raw, ok := c.Get("permissions")
	if !ok {
		return false
	}
	codes, ok := raw.([]string)
	if !ok {
		return false
	}
	for _, item := range codes {
		if item == "*" || item == code {
			return true
		}
	}
	return false
}

// truncateAuditText truncates audit meta text (guards against an oversized
// error string in the failure reason blowing up the row).
func truncateAuditText(s string, max int) string {
	if utf8.RuneCountInString(s) <= max {
		return s
	}
	runes := []rune(s)
	return string(runes[:max]) + "…"
}
