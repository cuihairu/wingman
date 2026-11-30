package handlers

import (
	"net/http"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// SettingsHandler settings handler
type SettingsHandler struct {
	db *gorm.DB
}

// NewSettingsHandler creates the settings handler
func NewSettingsHandler(db *gorm.DB) *SettingsHandler {
	return &SettingsHandler{db: db}
}

// HandleGetSettings get settings
// @Summary      Get system settings
// @Description  Returns DB settings with defaults filled in; requires settings:view permission (the dashboard compatibility path /settings is equivalent)
// @Tags         settings
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /v1/settings [get]
// @Router       /settings [get]
func (h *SettingsHandler) HandleGetSettings(c *gin.Context) {
	var settings []models.Settings
	h.db.Find(&settings)

	data := gin.H{}
	for _, s := range settings {
		data[s.Key] = s.Value
	}

	// Fill in default values
	defaults := gin.H{
		"serverPort": "9527",
		"logLevel":   "info",
		"maxScripts": "10",
	}
	for k, v := range defaults {
		if _, exists := data[k]; !exists {
			data[k] = v
		}
	}

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data":    data,
	})
}

// HandleUpdateSettings update settings
// @Summary      Update system settings
// @Description  Upserts entries one by one by key-value; requires settings:edit permission (the dashboard compatibility path /settings is equivalent)
// @Tags         settings
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  object  true  "Settings key-value pairs"  example({"logLevel":"debug"})
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /v1/settings [put]
// @Router       /settings [put]
func (h *SettingsHandler) HandleUpdateSettings(c *gin.Context) {
	var req map[string]string
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": err.Error()})
		return
	}

	for key, value := range req {
		var setting models.Settings
		result := h.db.Where("key = ?", key).First(&setting)
		if result.Error == gorm.ErrRecordNotFound {
			h.db.Create(&models.Settings{Key: key, Value: value})
		} else {
			h.db.Model(&setting).Update("value", value)
		}
	}

	c.JSON(http.StatusOK, gin.H{"success": true})
}

// Keep legacy functions for backward compatibility
// HandleGetSettingsLegacy static settings for the legacy v1 route (no DB)
func HandleGetSettings(c *gin.Context) {
	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data": gin.H{
			"serverPort": 8888,
			"httpPort":   9527,
			"logLevel":   "info",
			"maxScripts": 10,
		},
	})
}

// HandleUpdateSettings static update for the legacy v1 route
func HandleUpdateSettings(c *gin.Context) {
	c.JSON(http.StatusOK, gin.H{
		"success": true,
	})
}
