package handlers

import (
	"net/http"
	"strconv"
	"strings"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// AgentTokenHandler per-agent registration token management (A3-P2,
// docs/agent-token-auth-design.md §6.2): issue/revoke/list plus audit logging.
// Verification point is agent.FrameListener (dual-source coexistence, env
// whitelist fallback); this handler only manages the token lifecycle.
type AgentTokenHandler struct {
	store *agent.TokenStore
	db    *gorm.DB
}

func NewAgentTokenHandler(store *agent.TokenStore, db *gorm.DB) *AgentTokenHandler {
	return &AgentTokenHandler{store: store, db: db}
}

// HandleList registration token list
// @Summary      Registration token list
// @Description  Returns all agent registration tokens (prefix only, no hashes or plaintext)
// @Tags         agent-tokens
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Router       /agent-tokens [get]
func (h *AgentTokenHandler) HandleList(c *gin.Context) {
	list, err := h.store.List()
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{
			"success": false,
			"error":   "failed to list tokens: " + err.Error(),
		})
		return
	}
	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data":    list,
	})
}

// HandleCreate issue a registration token
// @Summary      Issue a registration token
// @Description  Generates a new token; the plaintext is returned only once in this response, only the hash is stored. When agentId is non-empty the token is bound to that agent
// @Tags         agent-tokens
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        body  body  object  true  "{label, agentId?}"
// @Success      200   {object}  map[string]interface{}
// @Failure      400   {object}  ErrorResponse
// @Router       /agent-tokens [post]
func (h *AgentTokenHandler) HandleCreate(c *gin.Context) {
	var req struct {
		Label   string `json:"label"`
		AgentID string `json:"agentId"`
	}
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{
			"success": false,
			"error":   "invalid request body: " + err.Error(),
		})
		return
	}
	req.Label = strings.TrimSpace(req.Label)
	if req.Label == "" {
		c.JSON(http.StatusBadRequest, gin.H{
			"success": false,
			"error":   "label is required",
		})
		return
	}

	_, actor, _ := middleware.GetCurrentUser(c)
	plain, rec, err := h.store.Create(req.Label, req.AgentID, actor)
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{
			"success": false,
			"error":   "failed to create token: " + err.Error(),
		})
		return
	}

	WriteAuditLog(h.db, actor, "agenttoken.create", rec.Prefix, map[string]any{
		"token_id": rec.ID,
		"label":    rec.Label,
		"agent_id": rec.AgentID,
	})

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		// The plaintext appears only this once; closing the page makes it unrecoverable (rotation means reissuing)
		"data": gin.H{
			"token":  plain,
			"record": rec,
		},
	})
}

// HandleRevoke revoke a registration token
// @Summary      Revoke a registration token
// @Description  The token becomes invalid immediately after revocation (already-revoked tokens return success:true, idempotent)
// @Tags         agent-tokens
// @Produce      json
// @Security     BearerAuth
// @Param        id  path  int  true  "Token ID"
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Router       /agent-tokens/{id} [delete]
func (h *AgentTokenHandler) HandleRevoke(c *gin.Context) {
	id, err := strconv.ParseUint(c.Param("id"), 10, 64)
	if err != nil || id == 0 {
		c.JSON(http.StatusBadRequest, gin.H{
			"success": false,
			"error":   "invalid token id",
		})
		return
	}

	revoked, err := h.store.Revoke(uint(id))
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{
			"success": false,
			"error":   "failed to revoke token: " + err.Error(),
		})
		return
	}

	if revoked {
		_, actor, _ := middleware.GetCurrentUser(c)
		WriteAuditLog(h.db, actor, "agenttoken.revoke", strconv.FormatUint(id, 10), map[string]any{
			"token_id": id,
		})
	}

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data": gin.H{
			"revoked": revoked,
		},
	})
}
