package rbac

import (
	"errors"
	"strings"
	"testing"

	"gorm.io/gorm"
)

// A permission-catalog query failure during Seed should return the error as-is.
func TestSeedPermissionsQueryFailure(t *testing.T) {
	db := newTestDB(t)
	// Inject a query failure only for the permissions table (roles/role_permissions are unaffected)
	db.Callback().Query().Before("gorm:query").Register("test:fail-perms", func(tx *gorm.DB) {
		if tx.Statement.Table == "permissions" {
			tx.AddError(errors.New("forced permissions failure"))
		}
	})
	if err := Seed(db); err == nil {
		t.Fatal("Seed should surface permissions query error")
	}
}

// A builtin-role permission sync (code IN query) failure during Seed should return the error as-is.
// The injection must distinguish step 1's `code = ?` catalog query from step 2's `code IN (?)`
// bulk sync, otherwise Seed returns early at an earlier branch (that branch is already
// covered by the test above).
func TestSeedRolePermissionSyncFailure(t *testing.T) {
	db := newTestDB(t)
	db.Callback().Query().After("gorm:query").Register("test:fail-perms-in", func(tx *gorm.DB) {
		if tx.Statement != nil && tx.Statement.Table == "permissions" &&
			strings.Contains(strings.ToUpper(tx.Statement.SQL.String()), "CODE IN") {
			tx.AddError(errors.New("forced role permission sync failure"))
		}
	})
	if err := Seed(db); err == nil {
		t.Fatal("Seed should surface role permission sync error")
	}
}
