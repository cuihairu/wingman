package handlers

// Session recording retrieval (design docs/remote-gateway-guacamole-design.md §16/DG-9).
//
// guacd writes sessions whose tickets enable record as .mjs files (Guacamole
// session format) under recording-path (a guacd container volume); the Go
// server exposes list/download/delete through its own mount point of the
// shared volume (WINGMAN_RECORDING_DIR). File names are generated on the
// gateway side ({agentID}-{sessionID}.mjs), correlatable with audit records
// from the same source.
//
// Permissions: list/download need desktop:view, delete needs desktop:control
// (route-level PermissionRequired); download and delete each write one audit
// entry, while the high-frequency list is not audited (same policy as the
// agents list). Playback: .mjs is the official format, and guacenc can convert
// it offline to mp4 after download; in-browser playback is a long-term item
// (session-player is not distributed via npm).

import (
	"net/http"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"time"

	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// recordingEntry is one recording entry (list response).
type recordingEntry struct {
	Name       string `json:"name"`
	SizeBytes  int64  `json:"sizeBytes"`
	ModifiedAt string `json:"modifiedAt"`
}

// RecordingsHandler retrieves recordings: it reads the shared volume directory
// with no protocol interaction (guacd does the writing; this handler only
// enumerates the file system and performs safety checks).
type RecordingsHandler struct {
	db           *gorm.DB
	recordingDir string
}

// NewRecordingsHandler is the constructor. An empty recordingDir means
// recording is not configured (the API returns a structured 501, matching the
// contract shape of the debugger direct-connect mode).
func NewRecordingsHandler(db *gorm.DB, recordingDir string) *RecordingsHandler {
	return &RecordingsHandler{db: db, recordingDir: strings.TrimSpace(recordingDir)}
}

// configured reports whether recording retrieval is available.
func (rh *RecordingsHandler) configured() bool {
	return rh.recordingDir != ""
}

// recordingNotConfigured emits a structured 501 (following the debugger
// precedent: when a capability is not configured, return guidance instead of
// a bare stub).
func recordingNotConfigured(c *gin.Context) {
	c.JSON(http.StatusNotImplemented, gin.H{
		"success": false,
		"error":   "session recording not configured",
		"hint":    "set WINGMAN_GUACD_RECORDING_PATH and WINGMAN_RECORDING_DIR to enable (see docs/remote-gateway-guacamole-design.md §16)",
	})
}

// resolveRecordingName validates and resolves a recording name (basename
// allowlist: rules out path traversal; only the .mjs suffix is accepted —
// other files in the directory are out of this API's scope). Both separators
// are rejected explicitly: the server can be deployed cross-platform, and on
// Windows '\' is also a separator.
func resolveRecordingName(name string) (string, bool) {
	if name == "" || name != filepath.Base(name) || name == "." || name == ".." {
		return "", false
	}
	if strings.ContainsAny(name, `/\`) {
		return "", false
	}
	if !strings.HasSuffix(name, ".mjs") {
		return "", false
	}
	return name, true
}

// HandleList GET /api/remote/recordings: lists .mjs recordings, newest first by modification time.
// @Summary      List session recordings
// @Description  Lists .mjs session recordings in the guacd recording directory (newest first by modification time); returns 501 guidance when recording is not configured
// @Tags         remote
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Failure      501  {object}  ErrorResponse
// @Router       /remote/recordings [get]
func (rh *RecordingsHandler) HandleList(c *gin.Context) {
	if !rh.configured() {
		recordingNotConfigured(c)
		return
	}
	entries, err := os.ReadDir(rh.recordingDir)
	if err != nil {
		if os.IsNotExist(err) {
			// create-recording-path=true makes guacd create the directory on its
			// first recording; the directory being absent before any recording
			// exists is a normal state
			c.JSON(http.StatusOK, gin.H{"success": true, "data": []recordingEntry{}})
			return
		}
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to read recordings directory"})
		return
	}
	list := make([]recordingEntry, 0, len(entries))
	for _, e := range entries {
		if e.IsDir() || !strings.HasSuffix(e.Name(), ".mjs") {
			continue
		}
		info, err := e.Info()
		if err != nil {
			continue // race with a concurrent delete: skip this entry
		}
		list = append(list, recordingEntry{
			Name:       e.Name(),
			SizeBytes:  info.Size(),
			ModifiedAt: info.ModTime().UTC().Format(time.RFC3339),
		})
	}
	sort.Slice(list, func(i, j int) bool {
		return list[i].ModifiedAt > list[j].ModifiedAt
	})
	c.JSON(http.StatusOK, gin.H{"success": true, "data": list})
}

// HandleDownload GET /api/remote/recordings/:name/download.
// @Summary      Download a session recording
// @Description  Downloads the specified .mjs recording (Guacamole session format, convertible offline to mp4 with guacenc); writes a desktop.recording_download audit entry
// @Tags         remote
// @Produce      octet-stream
// @Security     BearerAuth
// @Param        name  path  string  true  "recording file name (basename with .mjs suffix)"
// @Success      200  {file}  file
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      404  {object}  ErrorResponse
// @Failure      501  {object}  ErrorResponse
// @Router       /remote/recordings/{name}/download [get]
func (rh *RecordingsHandler) HandleDownload(c *gin.Context) {
	if !rh.configured() {
		recordingNotConfigured(c)
		return
	}
	name := c.Param("name")
	base, ok := resolveRecordingName(name)
	if !ok {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid recording name"})
		return
	}
	full := filepath.Join(rh.recordingDir, base)
	if _, err := os.Stat(full); err != nil {
		if os.IsNotExist(err) {
			c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "recording not found"})
			return
		}
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to stat recording"})
		return
	}

	actor, _ := actorName(c)
	WriteAuditLog(rh.db, actor, "desktop.recording_download", base, map[string]any{
		"sizeBytes": fileSizeOf(full),
	})

	// FileAttachment sets Content-Disposition (download semantics) and infers
	// the correct Content-Type; .mjs is served straight from the file
	c.FileAttachment(full, base)
}

// HandleDelete DELETE /api/remote/recordings/:name.
// @Summary      Delete a session recording
// @Description  Deletes the specified .mjs recording; writes a desktop.recording_delete audit entry
// @Tags         remote
// @Produce      json
// @Security     BearerAuth
// @Param        name  path  string  true  "recording file name (basename with .mjs suffix)"
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      404  {object}  ErrorResponse
// @Failure      501  {object}  ErrorResponse
// @Router       /remote/recordings/{name} [delete]
func (rh *RecordingsHandler) HandleDelete(c *gin.Context) {
	if !rh.configured() {
		recordingNotConfigured(c)
		return
	}
	name := c.Param("name")
	base, ok := resolveRecordingName(name)
	if !ok {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid recording name"})
		return
	}
	full := filepath.Join(rh.recordingDir, base)
	if _, err := os.Stat(full); err != nil {
		if os.IsNotExist(err) {
			c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "recording not found"})
			return
		}
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to stat recording"})
		return
	}
	if err := os.Remove(full); err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to delete recording"})
		return
	}

	actor, _ := actorName(c)
	WriteAuditLog(rh.db, actor, "desktop.recording_delete", base, nil)

	c.JSON(http.StatusOK, gin.H{"success": true})
}

// fileSizeOf reports the file size on a best-effort basis (for audit meta;
// returns 0 on failure).
func fileSizeOf(path string) int64 {
	info, err := os.Stat(path)
	if err != nil {
		return 0
	}
	return info.Size()
}
