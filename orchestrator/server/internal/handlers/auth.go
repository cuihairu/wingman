package handlers

import (
	"log"
	"net/http"
	"os"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/security"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// AuthHandler authentication handler
type AuthHandler struct {
	db *gorm.DB
}

// NewAuthHandler creates the authentication handler
func NewAuthHandler(db *gorm.DB) *AuthHandler {
	return &AuthHandler{db: db}
}

// HandleLogin login
// @Summary      User login
// @Description  Verifies username and password, returns a JWT; failed logins are rate-limited by IP
// @Tags         auth
// @Accept       json
// @Produce      json
// @Param        request  body      object  true  "Login credentials"  example({"username":"admin","password":"secret"})
// @Success      200      {object}  map[string]interface{}
// @Failure      400      {object}  ErrorResponse
// @Failure      401      {object}  ErrorResponse
// @Failure      429      {object}  ErrorResponse
// @Router       /v1/auth/login [post]
func (h *AuthHandler) HandleLogin(c *gin.Context) {
	// Get rate limiter and client IP for tracking failed attempts
	rl := middleware.GetRateLimiter()
	clientIP := c.ClientIP()

	var req struct {
		Username string `json:"username" binding:"required"`
		Password string `json:"password" binding:"required"`
	}

	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "Username and password required"})
		return
	}

	var user models.User
	if err := h.db.Where("username = ?", req.Username).First(&user).Error; err != nil {
		// Rate limiting based on IP, but also use username as part of the key for better tracking
		// This prevents an attacker from trying multiple usernames from the same IP
		key := clientIP + ":" + req.Username
		rl.Check(key) // Increment the counter (we don't care about return value here as we're already using middleware)
		WriteAuditLog(h.db, req.Username, "login_fail", "auth.login", loginAuditMeta(clientIP, c.GetHeader("User-Agent"), "user_not_found"))
		c.JSON(http.StatusUnauthorized, gin.H{
			"success": false,
			"error":   "Invalid credentials",
		})
		return
	}

	if !security.VerifyPassword(user.Password, req.Password) {
		// Track failed attempts by IP and username combination
		key := clientIP + ":" + req.Username
		rl.Check(key)
		WriteAuditLog(h.db, req.Username, "login_fail", "auth.login", loginAuditMeta(clientIP, c.GetHeader("User-Agent"), "invalid_password"))
		c.JSON(http.StatusUnauthorized, gin.H{
			"success": false,
			"error":   "Invalid credentials",
		})
		return
	}
	if !user.Active {
		WriteAuditLog(h.db, user.Username, "login_fail", "auth.login", loginAuditMeta(clientIP, c.GetHeader("User-Agent"), "inactive_user"))
		c.JSON(http.StatusForbidden, gin.H{
			"success": false,
			"error":   "User is disabled",
		})
		return
	}

	// Record successful login to reset the rate limit counter.
	// The middleware counts by bare clientIP (the sole basis for bans), so the same key must be reset here —
	// previously passing the ip:username composite key left the ban counter uncleared after a successful login
	rl.RecordSuccess(clientIP)
	WriteAuditLog(h.db, user.Username, "login", "auth.login", loginAuditMeta(clientIP, c.GetHeader("User-Agent"), "success"))

	token, err := middleware.GenerateToken(user.ID, user.Username, user.Role)
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{
			"success": false,
			"error":   "Failed to generate token",
		})
		return
	}
	now := time.Now()
	if err := h.db.Model(&user).Update("last_login_at", now).Error; err != nil {
		log.Printf("Failed to update last login time for user %s: %v", user.Username, err)
	}

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"token":   token,
		"user": gin.H{
			"id":       user.ID,
			"username": user.Username,
			"role":     user.Role,
			"active":   user.Active,
		},
	})
}

func loginAuditMeta(clientIP, userAgent, result string) map[string]any {
	return map[string]any{
		"ip":         clientIP,
		"ua":         userAgent,
		"user_agent": userAgent,
		"result":     result,
	}
}

// HandleLogout logout
// @Summary      User logout
// @Description  Stateless JWT; the client just discards the token; requires a valid Bearer token
// @Tags         auth
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Router       /v1/auth/logout [post]
func (h *AuthHandler) HandleLogout(c *gin.Context) {
	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"error":   "Logged out",
	})
}

// InitAdmin initializes the admin account
func (h *AuthHandler) InitAdmin() {
	var count int64
	h.db.Model(&models.User{}).Count(&count)
	if count == 0 {
		password := os.Getenv("WINGMAN_ADMIN_PASSWORD")
		if password == "" {
			log.Println("No users exist. Set WINGMAN_ADMIN_PASSWORD to bootstrap the initial admin account.")
			return
		}
		hash, err := security.HashPassword(password)
		if err != nil {
			log.Printf("Failed to hash bootstrap admin password: %v", err)
			return
		}
		admin := models.User{
			Username: "admin",
			Password: hash,
			Role:     "admin",
			Active:   true,
		}
		h.db.Create(&admin)
	}
}
