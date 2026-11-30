package handlers

// Common helpers shared across handler files. Only helpers used by multiple
// domain files are collected here; file-private helpers stay in their own
// file, and cross-cutting domain functions (e.g. WriteAuditLog) stay in
// their owning domain.

import (
	"fmt"
	"strings"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/gin-gonic/gin"
)

// parsePositiveInt parses a positive-integer query parameter; empty or
// invalid values fall back to fallback. Shared by paginated endpoints
// (audit/messages/users pagination).
func parsePositiveInt(value string, fallback int) int {
	if strings.TrimSpace(value) == "" {
		return fallback
	}
	var result int
	_, err := fmt.Sscanf(value, "%d", &result)
	if err != nil || result <= 0 {
		return fallback
	}
	return result
}

// actorName returns the current actor (username + ID) from the request
// context, for use in audit/operation logs.
func actorName(c *gin.Context) (string, uint) {
	_, username, _ := middleware.GetCurrentUser(c)
	userID, _ := c.Get("user_id")
	id, _ := userID.(uint)
	return username, id
}

// isUniqueConstraint reports whether the database error is a unique-constraint
// violation (covering both the SQLite and MySQL wording).
func isUniqueConstraint(err error) bool {
	if err == nil {
		return false
	}
	msg := err.Error()
	return strings.Contains(msg, "UNIQUE constraint") || strings.Contains(msg, "Duplicate entry")
}
