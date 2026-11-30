package handlers

import (
	"net/http"

	"github.com/gin-gonic/gin"
)

// ScreenshotHandler screenshot handler
type ScreenshotHandler struct {
	hub interface {
		BroadcastEvent(eventType string, data interface{})
	}
}

// NewScreenshotHandler creates the screenshot handler
func NewScreenshotHandler(hub interface {
	BroadcastEvent(eventType string, data interface{})
}) *ScreenshotHandler {
	return &ScreenshotHandler{hub: hub}
}

// ScreenshotRequest screenshot request
type ScreenshotRequest struct {
	Image     string `json:"image"`
	Width     int    `json:"width"`
	Height    int    `json:"height"`
	Timestamp int64  `json:"timestamp"`
}

// Maximum screenshot base64 size (10MiB)
const maxScreenshotSize = 10 * 1024 * 1024

// HandleScreenshot handles screenshot reporting
// @Summary      Report a screenshot and broadcast it
// @Description  Validates the base64 size (<= 10MiB), then broadcasts it over WebSocket to all dashboard clients
// @Tags         screenshot
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  ScreenshotRequest  true  "Screenshot data"
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Router       /v1/screenshot [post]
func (h *ScreenshotHandler) HandleScreenshot(c *gin.Context) {
	var req ScreenshotRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{
			"success": false,
			"error":   "Invalid request: " + err.Error(),
		})
		return
	}

	// Validate required fields
	if req.Image == "" {
		c.JSON(http.StatusBadRequest, gin.H{
			"success": false,
			"error":   "Missing image data",
		})
		return
	}

	// Validate image size to guard against memory pressure and WebSocket broadcast storms
	if len(req.Image) > maxScreenshotSize {
		c.JSON(http.StatusBadRequest, gin.H{
			"success": false,
			"error":   "Screenshot image too large (max 10MB)",
		})
		return
	}

	// Broadcast the screenshot over WebSocket to all connected clients
	h.hub.BroadcastEvent("screenshot", gin.H{
		"image":     req.Image,
		"width":     req.Width,
		"height":    req.Height,
		"timestamp": req.Timestamp,
	})

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data": gin.H{
			"message": "Screenshot received and broadcasted",
		},
	})
}
