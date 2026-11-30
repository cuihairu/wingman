package handlers

import (
	"net/http"
	"strings"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/rbac"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/security"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// ProfileHandler exposes the minimum profile surface required by the dashboard.
type ProfileHandler struct {
	db *gorm.DB
}

func NewProfileHandler(db *gorm.DB) *ProfileHandler {
	return &ProfileHandler{db: db}
}

// HandleGetProfile returns the current user's profile
// @Summary      Get the current user's profile
// @Description  Returns the basic profile and role of the currently logged-in user
// @Tags         profile
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Router       /v1/profile [get]
func (h *ProfileHandler) HandleGetProfile(c *gin.Context) {
	user, ok := h.currentUser(c)
	if !ok {
		return
	}

	c.JSON(http.StatusOK, profilePayload(user))
}

// HandleGetGames returns the user's game list
// @Summary      User game list
// @Description  Placeholder endpoint; currently returns an empty list
// @Tags         profile
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Router       /v1/profile/games [get]
func (h *ProfileHandler) HandleGetGames(c *gin.Context) {
	c.JSON(http.StatusOK, gin.H{
		"games": []any{},
	})
}

// HandleGetPermissions returns the current user's permission codes
// @Summary      Get the current user's permission codes (expanded as resource:action)
// @Description  Returns the current user's list of permission codes (admin gets the wildcard * appended)
// @Tags         profile
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /v1/profile/permissions [get]
func (h *ProfileHandler) HandleGetPermissions(c *gin.Context) {
	user, ok := h.currentUser(c)
	if !ok {
		return
	}
	role := user.Role
	isAdmin := rbac.IsAdmin(role)

	codes, err := rbac.UserPermissionCodes(h.db, user.ID)
	if err != nil || codes == nil {
		codes = []string{}
	}

	// Permission codes serve as frontend access tokens (resource:action form, aligned with access.ts)
	permissionIDs := codes
	if isAdmin && !contains(permissionIDs, rbac.Wildcard) {
		permissionIDs = append([]string{rbac.Wildcard}, permissionIDs...)
	}

	permissions := make([]gin.H, 0, len(codes))
	for _, code := range codes {
		perm := codeToPermission(code)
		permissions = append(permissions, perm)
	}

	c.JSON(http.StatusOK, gin.H{
		"permissions":   permissions,
		"admin":         isAdmin,
		"roles":         []string{role},
		"permissionIDs": permissionIDs,
	})
}

// codeToPermission expands a permission code into the {resource, actions[]} structure the frontend expects
func codeToPermission(code string) gin.H {
	resource, action := code, "*"
	if idx := strings.Index(code, ":"); idx > 0 {
		resource = code[:idx]
		action = code[idx+1:]
	}
	return gin.H{
		"code":     code,
		"resource": resource,
		"actions":  []string{action},
	}
}

// HandleUpdateProfile updates the current user's profile
// @Summary      Update the current user's profile
// @Description  Supports updating nickname/email/phone/avatar (all optional fields)
// @Tags         profile
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  object  true  "profile fields"  example({"nickname":"Alice","email":"a@example.com"})
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      500  {object}  ErrorResponse
// @Router       /v1/profile [put]
func (h *ProfileHandler) HandleUpdateProfile(c *gin.Context) {
	user, ok := h.currentUser(c)
	if !ok {
		return
	}

	var req struct {
		Nickname *string `json:"nickname"`
		Email    *string `json:"email"`
		Phone    *string `json:"phone"`
		Avatar   *string `json:"avatar"`
	}
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid request"})
		return
	}

	updates := map[string]any{}
	if req.Nickname != nil {
		updates["nickname"] = strings.TrimSpace(*req.Nickname)
	}
	if req.Email != nil {
		updates["email"] = strings.TrimSpace(*req.Email)
	}
	if req.Phone != nil {
		updates["phone"] = strings.TrimSpace(*req.Phone)
	}
	if req.Avatar != nil {
		updates["avatar"] = strings.TrimSpace(*req.Avatar)
	}
	if len(updates) > 0 {
		if err := h.db.Model(&user).Updates(updates).Error; err != nil {
			c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to update profile"})
			return
		}
		h.db.First(&user, user.ID)
	}

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"profile": profilePayload(user),
	})
}

// HandleUpdatePassword changes the current user's password
// @Summary      Change the current user's password
// @Description  Verifies the old password and the strength of the new password before updating
// @Tags         profile
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  object  true  "old and new passwords"  example({"oldPassword":"...","newPassword":"..."})
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      500  {object}  ErrorResponse
// @Router       /v1/profile/password [put]
func (h *ProfileHandler) HandleUpdatePassword(c *gin.Context) {
	user, ok := h.currentUser(c)
	if !ok {
		return
	}

	var req struct {
		OldPassword string `json:"oldPassword" binding:"required"`
		NewPassword string `json:"newPassword" binding:"required"`
	}
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "oldPassword and newPassword are required"})
		return
	}
	if !security.VerifyPassword(user.Password, req.OldPassword) {
		c.JSON(http.StatusUnauthorized, gin.H{"success": false, "error": "invalid current password"})
		return
	}
	if !security.ValidatePasswordStrength(req.NewPassword) {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "password does not meet strength requirements"})
		return
	}

	hash, err := security.HashPassword(req.NewPassword)
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to hash password"})
		return
	}
	if err := h.db.Model(&user).Update("password", hash).Error; err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to update password"})
		return
	}

	c.JSON(http.StatusOK, gin.H{"success": true})
}

func (h *ProfileHandler) currentUser(c *gin.Context) (models.User, bool) {
	userID, _, _ := middleware.GetCurrentUser(c)
	var user models.User
	if userID == 0 || h.db.First(&user, userID).Error != nil {
		c.JSON(http.StatusUnauthorized, gin.H{"success": false, "error": "user not found"})
		return models.User{}, false
	}
	return user, true
}

func fallbackProfileValue(value, defaultValue string) string {
	if strings.TrimSpace(value) == "" {
		return defaultValue
	}
	return value
}

func profilePayload(user models.User) gin.H {
	displayName := fallbackProfileValue(user.Nickname, user.Username)
	return gin.H{
		"id":          user.ID,
		"username":    user.Username,
		"nickname":    displayName,
		"displayName": displayName,
		"email":       user.Email,
		"phone":       user.Phone,
		"avatar":      user.Avatar,
		"roles":       []string{user.Role},
		"active":      user.Active,
		"createdAt":   user.CreatedAt,
		"updatedAt":   user.UpdatedAt,
		"lastLoginAt": user.LastLoginAt,
	}
}

func contains(values []string, target string) bool {
	for _, value := range values {
		if strings.EqualFold(strings.TrimSpace(value), target) {
			return true
		}
	}
	return false
}
