package handlers

import (
	"net/http"
	"strings"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

type MessageHandler struct {
	db *gorm.DB
}

func NewMessageHandler(db *gorm.DB) *MessageHandler {
	return &MessageHandler{db: db}
}

type messageDTO struct {
	ID        uint   `json:"id"`
	Title     string `json:"title"`
	Content   string `json:"content"`
	Status    string `json:"status"`
	Category  string `json:"category"`
	Source    string `json:"source"`
	CreatedAt string `json:"createdAt"`
}

func toMessageDTO(message models.Message, read bool) messageDTO {
	createdAt := ""
	if !message.CreatedAt.IsZero() {
		createdAt = message.CreatedAt.Format("2006-01-02 15:04:05")
	}
	status := "unread"
	if read || strings.EqualFold(strings.TrimSpace(message.Status), "read") {
		status = "read"
	}
	return messageDTO{
		ID:        message.ID,
		Title:     message.Title,
		Content:   message.Content,
		Status:    status,
		Category:  message.Category,
		Source:    message.Source,
		CreatedAt: createdAt,
	}
}

// readExistsSubquery returns an EXISTS subquery against message_reads for the current user.
// Callers embed it in a Where clause to determine the per-user read state.
func (h *MessageHandler) readExistsSubquery(userID uint) *gorm.DB {
	return h.db.Model(&models.MessageRead{}).
		Select("1").
		Where("message_id = messages.id AND user_id = ?", userID)
}

// visibleQuery returns the base query for messages visible to the current user (direct to them + broadcasts; admin sees all).
func (h *MessageHandler) visibleQuery(userID uint, username, role string) *gorm.DB {
	query := h.db.Model(&models.Message{})
	if strings.EqualFold(role, "admin") {
		return query
	}
	return query.Where("recipient = ? OR recipient = ?", username, "*")
}

// HandleList lists in-app messages
// @Summary      List in-app messages (with per-user read state)
// @Description  Returns a paginated list of messages visible to the current user (direct to them + broadcasts; admin sees all)
// @Tags         messages
// @Produce      json
// @Security     BearerAuth
// @Param        page       query  int     false  "Page number"             default(1)
// @Param        pageSize   query  int     false  "Items per page (max 100)" default(20)
// @Param        status     query  string  false  "read|unread|all"
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Failure      500  {object}  ErrorResponse
// @Router       /messages [get]
func (h *MessageHandler) HandleList(c *gin.Context) {
	userID, username, role := middleware.GetCurrentUser(c)
	page := parsePositiveInt(c.Query("page"), 1)
	size := parsePositiveInt(firstNonEmptyMessageParam(c.Query("pageSize"), c.Query("size")), 20)
	if size > 100 {
		size = 100
	}

	query := h.visibleQuery(userID, username, role).Order("created_at desc")

	// Filter by per-user read state (covers broadcast messages sharing a single row).
	if status := strings.TrimSpace(c.Query("status")); status != "" && !strings.EqualFold(status, "all") {
		readExists := h.readExistsSubquery(userID)
		if strings.EqualFold(status, "read") {
			query = query.Where("EXISTS (?)", readExists)
		} else if strings.EqualFold(status, "unread") {
			query = query.Where("NOT EXISTS (?)", readExists)
		}
	}

	var total int64
	query.Count(&total)

	var rows []models.Message
	if err := query.Offset((page - 1) * size).Limit(size).Find(&rows).Error; err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to load messages"})
		return
	}

	readSet, err := h.loadReadSet(userID, rows)
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to load message state"})
		return
	}

	items := make([]messageDTO, 0, len(rows))
	for _, row := range rows {
		_, read := readSet[row.ID]
		items = append(items, toMessageDTO(row, read))
	}
	c.JSON(http.StatusOK, gin.H{"items": items, "total": total})
}

// HandleUnreadCount returns the unread message count
// @Summary      Unread message count (per-user)
// @Description  Returns the number of visible messages the current user has not read
// @Tags         messages
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Router       /messages/unread-count [get]
func (h *MessageHandler) HandleUnreadCount(c *gin.Context) {
	userID, username, role := middleware.GetCurrentUser(c)
	query := h.visibleQuery(userID, username, role).
		Where("NOT EXISTS (?)", h.readExistsSubquery(userID))
	var count int64
	query.Count(&count)
	c.JSON(http.StatusOK, gin.H{"count": count})
}

// HandleMarkRead marks a single message as read
// @Summary      Mark a message as read
// @Description  Idempotently writes a message_reads record for the current user (broadcast messages are isolated per user)
// @Tags         messages
// @Produce      json
// @Security     BearerAuth
// @Param        id  path  int  true  "message ID"
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      500  {object}  ErrorResponse
// @Router       /messages/{id}/read [post]
func (h *MessageHandler) HandleMarkRead(c *gin.Context) {
	userID, _, _ := middleware.GetCurrentUser(c)
	id := parsePositiveInt(c.Param("id"), 0)
	if id == 0 {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid message id"})
		return
	}

	if err := h.markRead(userID, uint(id)); err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to update message"})
		return
	}
	c.JSON(http.StatusOK, gin.H{"success": true})
}

// HandleMarkAllRead marks all visible messages as read
// @Summary      Mark all as read
// @Description  Writes read records for every visible unread message of the current user
// @Tags         messages
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Failure      500  {object}  ErrorResponse
// @Router       /messages/read-all [post]
func (h *MessageHandler) HandleMarkAllRead(c *gin.Context) {
	userID, username, role := middleware.GetCurrentUser(c)

	// Collect the IDs of all unread messages for the current user (visible with no message_reads record).
	var ids []uint
	if err := h.visibleQuery(userID, username, role).
		Where("NOT EXISTS (?)", h.readExistsSubquery(userID)).
		Pluck("id", &ids).Error; err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to update messages"})
		return
	}

	for _, id := range ids {
		if err := h.markRead(userID, uint(id)); err != nil {
			c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to update messages"})
			return
		}
	}
	c.JSON(http.StatusOK, gin.H{"success": true})
}

// markRead idempotently writes a MessageRead record for (userID, messageID).
// Message.Status is no longer updated, to avoid polluting the read state of a broadcast message shared by multiple users.
func (h *MessageHandler) markRead(userID uint, messageID uint) error {
	if userID == 0 || messageID == 0 {
		return nil
	}
	record := models.MessageRead{UserID: userID, MessageID: messageID}
	return h.db.Where("user_id = ? AND message_id = ?", userID, messageID).
		FirstOrCreate(&record).Error
}

// loadReadSet returns the set of messageIDs the current user has read among the given messages.
func (h *MessageHandler) loadReadSet(userID uint, rows []models.Message) (map[uint]struct{}, error) {
	readSet := make(map[uint]struct{}, len(rows))
	if userID == 0 || len(rows) == 0 {
		return readSet, nil
	}
	ids := make([]uint, 0, len(rows))
	for _, r := range rows {
		ids = append(ids, r.ID)
	}
	var readRows []models.MessageRead
	if err := h.db.Where("user_id = ? AND message_id IN ?", userID, ids).Find(&readRows).Error; err != nil {
		return nil, err
	}
	for _, r := range readRows {
		readSet[r.MessageID] = struct{}{}
	}
	return readSet, nil
}

func firstNonEmptyMessageParam(values ...string) string {
	for _, value := range values {
		if strings.TrimSpace(value) != "" {
			return value
		}
	}
	return ""
}
