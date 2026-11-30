package handlers

import (
	"net/http"
	"strings"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

type FeedbackHandler struct {
	db *gorm.DB
}

func NewFeedbackHandler(db *gorm.DB) *FeedbackHandler {
	return &FeedbackHandler{db: db}
}

type createFeedbackReq struct {
	Category string `json:"category"`
	Content  string `json:"content" binding:"required"`
	Priority string `json:"priority"`
	Source   string `json:"source"`
}

// HandleCreate submits feedback
// @Summary      Submit feedback / permission request
// @Description  Persists a feedback record and creates in-app messages for the submitter and administrators (broadcast)
// @Tags         feedback
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  object  true  "Feedback content"  example({"category":"general","content":"...","priority":"normal","source":"dashboard"})
// @Success      201  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      500  {object}  ErrorResponse
// @Router       /feedback [post]
func (h *FeedbackHandler) HandleCreate(c *gin.Context) {
	_, username, _ := middleware.GetCurrentUser(c)
	var req createFeedbackReq
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "content is required"})
		return
	}

	category := strings.TrimSpace(req.Category)
	if category == "" {
		category = "general"
	}
	priority := strings.TrimSpace(req.Priority)
	if priority == "" {
		priority = "normal"
	}
	content := strings.TrimSpace(req.Content)
	if content == "" {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "content is required"})
		return
	}

	feedback := models.Feedback{
		Actor:    username,
		Category: category,
		Content:  content,
		Priority: priority,
		Source:   strings.TrimSpace(req.Source),
		Status:   "open",
	}
	if err := h.db.Create(&feedback).Error; err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to create feedback"})
		return
	}

	title := "Feedback submitted"
	if category == "permission_request" {
		title = "Permission request submitted"
	}
	h.db.Create(&models.Message{
		Recipient: username,
		Title:     title,
		Content:   "We have received your submission. Administrators can follow up in the audit and feedback records.",
		Status:    "unread",
		Category:  category,
		Source:    "feedback",
	})
	h.db.Create(&models.Message{
		Recipient: "*",
		Title:     "New user feedback",
		Content:   username + " submitted " + category + " feedback.",
		Status:    "unread",
		Category:  category,
		Source:    "feedback",
	})

	WriteAuditLog(h.db, username, "feedback.create", "feedback", map[string]any{
		"id":       feedback.ID,
		"category": category,
		"priority": priority,
		"source":   feedback.Source,
		"ip":       c.ClientIP(),
	})

	c.JSON(http.StatusCreated, gin.H{"success": true, "id": feedback.ID})
}
