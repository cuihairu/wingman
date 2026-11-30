package handlers

import (
	"net/http"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/gin-gonic/gin"
)

// WindowHandler handles window operations.
type WindowHandler struct {
	registry *agent.Registry
}

// NewWindowHandler creates a WindowHandler.
func NewWindowHandler(registry *agent.Registry) *WindowHandler {
	return &WindowHandler{registry: registry}
}

// HandleList returns the window list
// @Summary      List windows
// @Description  Forwards list_windows over the agent channel; when agentId is omitted, the first online agent is selected automatically
// @Tags         windows
// @Produce      json
// @Security     BearerAuth
// @Param        agentId  query  string  false  "Agent ID (defaults to auto-selecting an online agent)"
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Failure      502  {object}  ErrorResponse
// @Failure      503  {object}  ErrorResponse
// @Router       /v1/windows [get]
func (h *WindowHandler) HandleList(c *gin.Context) {
	// Get agentId from query parameter (optional for window list)
	agentId := c.Query("agentId")

	// Select agent based on agentId (or first online if not specified)
	onlineAgent := selectAgent(h.registry, agentId)
	if onlineAgent == nil {
		if agentId != "" {
			c.JSON(http.StatusServiceUnavailable, gin.H{
				"success": false,
				"error":   "specified agent not found or not online",
			})
		} else {
			c.JSON(http.StatusServiceUnavailable, gin.H{
				"success": false,
				"error":   "no available agent",
			})
		}
		return
	}

	client := onlineAgent.Client
	resp, err := client.SendCommandWithTimeout("list_windows", nil, 10*time.Second)
	if err != nil {
		c.JSON(http.StatusBadGateway, gin.H{
			"success": false,
			"error":   err.Error(),
		})
		return
	}

	if success, ok := resp["success"].(bool); ok && success {
		if data, ok := resp["data"]; ok {
			c.JSON(http.StatusOK, gin.H{
				"success": true,
				"data":    data,
			})
			return
		}
	}

	c.JSON(http.StatusOK, gin.H{
		"success": false,
		"error":   resp["message"],
	})
}
