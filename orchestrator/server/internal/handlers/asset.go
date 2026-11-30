package handlers

import (
	"encoding/base64"
	"errors"
	"net/http"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/assets"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// AssetHandler manages assets (script companion files such as template images):
// upload/list/content/delete plus distribution through the agent channel via
// asset.sync (Dispatcher Reuse; server storage -> target agents write to their
// local asset directories, with the written paths returned for scripts to
// reference; see docs/protocols.md ② and docs/architecture-decisions.md
// "Agent Groups & Batch Operations").
type AssetHandler struct {
	db       *gorm.DB
	store    *assets.Store
	registry *agent.Registry
}

// NewAssetHandler creates an asset handler.
func NewAssetHandler(db *gorm.DB, store *assets.Store, registry *agent.Registry) *AssetHandler {
	return &AssetHandler{db: db, store: store, registry: registry}
}

// AssetUploadRequest is an asset upload request (inline base64, 1MB limit same
// as MaxInlineScriptSize).
// @Description Asset name allowlist [A-Za-z0-9][A-Za-z0-9._-]{0,127} (no path separators, prevents traversal).
type AssetUploadRequest struct {
	// Name is the asset name (file name on disk, extension preserved)
	Name string `json:"name" binding:"required" example:"login_button.png"`
	// ContentBase64 is the base64-encoded content (base64.StdEncoding)
	ContentBase64 string `json:"contentBase64" binding:"required" example:"iVBORw0KGgo="`
}

// AssetSyncRequest is an asset distribution request (asset.sync command semantics).
type AssetSyncRequest struct {
	BatchAgentSelector
	// Name is the server-side asset name (must exist in server storage)
	Name string `json:"name" binding:"required" example:"login_button.png"`
}

// HandleUpload uploads an asset (server-side storage)
// @Summary      Upload an asset
// @Description  Uploads a script companion file such as a template image to server-side asset storage (1MB limit; same name overwrites,
// @Description  with sha256 updated along with the content serving as an implicit version number).
// @Tags         assets
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request body AssetUploadRequest true "asset name + base64 content"
// @Success      200  {object}  map[string]interface{} // upload result {success, data: assets.Meta}
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /assets [post]
func (h *AssetHandler) HandleUpload(c *gin.Context) {
	var req AssetUploadRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}
	if _, err := assets.SanitizeName(req.Name); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}
	content, err := base64.StdEncoding.DecodeString(req.ContentBase64)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "contentBase64 is not valid base64"})
		return
	}
	meta, err := h.store.Save(req.Name, content)
	if err != nil {
		switch {
		case errors.Is(err, assets.ErrAssetTooLarge):
			c.JSON(http.StatusRequestEntityTooLarge, gin.H{"success": false, "error": err.Error()})
		default:
			c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to save asset"})
		}
		return
	}
	c.JSON(http.StatusOK, gin.H{"success": true, "data": meta})
}

// HandleList lists server-side assets (metadata, sorted by name).
// @Summary      List assets
// @Description  Returns all assets in server-side storage (name/size/sha256/uploadedAt).
// @Tags         assets
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{} // list result {success, data: []assets.Meta}
// @Router       /assets [get]
func (h *AssetHandler) HandleList(c *gin.Context) {
	metas, err := h.store.List()
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to list assets"})
		return
	}
	c.JSON(http.StatusOK, gin.H{"success": true, "data": metas})
}

// HandleContent downloads the raw bytes of an asset.
// @Summary      Asset content
// @Description  Returns the raw content bytes by asset name (Content-Type: application/octet-stream).
// @Tags         assets
// @Produce      application/octet-stream
// @Security     BearerAuth
// @Param        name query string true "asset name"
// @Success      200  "asset content"
// @Failure      400  {object}  ErrorResponse
// @Failure      404  {object}  ErrorResponse
// @Router       /assets/content [get]
func (h *AssetHandler) HandleContent(c *gin.Context) {
	name := c.Query("name")
	if _, err := assets.SanitizeName(name); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}
	content, _, err := h.store.Get(name)
	if err != nil {
		if errors.Is(err, assets.ErrAssetNotFound) {
			c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "asset not found"})
			return
		}
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to read asset"})
		return
	}
	c.Data(http.StatusOK, "application/octet-stream", content)
}

// HandleDelete deletes a server-side asset.
// @Summary      Delete an asset
// @Description  Deletes the server-side asset content and metadata; does not cascade to distributed agent copies.
// @Tags         assets
// @Produce      json
// @Security     BearerAuth
// @Param        name query string true "asset name"
// @Success      200  {object}  map[string]interface{} // delete result {success}
// @Failure      400  {object}  ErrorResponse
// @Failure      404  {object}  ErrorResponse
// @Router       /assets [delete]
func (h *AssetHandler) HandleDelete(c *gin.Context) {
	name := c.Query("name")
	if _, err := assets.SanitizeName(name); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}
	if err := h.store.Delete(name); err != nil {
		if errors.Is(err, assets.ErrAssetNotFound) {
			c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "asset not found"})
			return
		}
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to delete asset"})
		return
	}
	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "asset.delete", name, nil)
	c.JSON(http.StatusOK, gin.H{"success": true, "data": map[string]any{"name": name}})
}

// HandleSync distributes an asset to agents selected by the selector (asset.sync
// command fan-out, 10s per agent)
// @Summary      Distribute an asset
// @Description  Sends asset.sync concurrently to multiple agents selected by the selector (union of agentIds/tags):
// @Description  the server-side asset content is inlined as base64 (same approach as run_script inlining), agents write it to their
// @Description  local asset directories, and the response data includes the written paths for each agent. Partial failures do not count as an overall failure:
// @Description  always returns 200, with per-agent outcomes in results (offline agents are marked "agent offline").
// @Tags         assets
// @Produce      json
// @Security     BearerAuth
// @Param        request body AssetSyncRequest true "selector + asset name"
// @Success      200  {object}  BatchSummaryResponse
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /assets/sync [post]
func (h *AssetHandler) HandleSync(c *gin.Context) {
	var req AssetSyncRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}
	if _, err := assets.SanitizeName(req.Name); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}
	content, meta, err := h.store.Get(req.Name)
	if err != nil {
		if errors.Is(err, assets.ErrAssetNotFound) {
			c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "asset not found"})
			return
		}
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to read asset"})
		return
	}

	ids, tagList, err := parseBatchSelector(req.AgentIDs, req.Tags)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	targets := resolveBatchTargets(h.registry, ids, tagList)
	encoded := base64.StdEncoding.EncodeToString(content)
	summary := runBatch(targets, func(info *agent.AgentInfo) (bool, string) {
		if info.Client == nil || info.Status != agent.StatusOnline {
			return false, "agent offline"
		}
		resp, err := info.Client.SendCommandWithTimeout("asset.sync", map[string]any{
			"name":          req.Name,
			"contentBase64": encoded,
			"sha256":        meta.Sha256,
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
	WriteAuditLog(h.db, actor, "asset.sync", req.Name, map[string]any{
		"sha256": meta.Sha256,
		"size":   meta.Size,
		"ids":    ids,
		"tags":   tagList,
	})

	c.JSON(http.StatusOK, gin.H{"success": true, "data": summary})
}
