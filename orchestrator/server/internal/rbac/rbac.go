// Package rbac provides role-permission-based access control resolution and builtin seed data.
//
// Design notes:
//   - User.Role is a string role code (compatible with existing JWT claims / RoleRequired),
//     corresponding to Role.Code.
//   - The admin role is a superuser; PermissionRequired and permission resolution pass it through.
//   - Permission codes use the "resource:action" form (e.g. users:manage), aligned with the
//     dashboard access.ts; "*" is the wildcard for all permissions.
package rbac

import (
	"errors"
	"strings"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"gorm.io/gorm"
)

// AdminRole is the superuser role code
const AdminRole = "admin"

// Wildcard is the wildcard permission code
const Wildcard = "*"

// builtinPermissions is the builtin permission catalog (resource:action)
var builtinPermissions = []models.Permission{
	{Code: "users:manage", Name: "User management", Description: "Create/edit/delete users and reset passwords", Category: "admin", Builtin: true},
	{Code: "roles:manage", Name: "Role management", Description: "Create/edit roles and assign permissions", Category: "admin", Builtin: true},
	{Code: "agents:view", Name: "View agents", Description: "View the agent list and status", Category: "agent", Builtin: true},
	{Code: "agents:manage", Name: "Manage agents", Description: "Control operations such as stopping an agent", Category: "agent", Builtin: true},
	{Code: "agenttokens:manage", Name: "Manage registration tokens", Description: "Issue/revoke agent registration tokens (A3-P2, admin only by default)", Category: "admin", Builtin: true},
	{Code: "scripts:view", Name: "View scripts", Description: "View the script list and contents", Category: "script", Builtin: true},
	{Code: "scripts:edit", Name: "Edit scripts", Description: "Create/save/delete scripts", Category: "script", Builtin: true},
	{Code: "scripts:run", Name: "Run scripts", Description: "Start/stop scripts", Category: "script", Builtin: true},
	{Code: "assets:manage", Name: "Manage assets", Description: "Upload/delete assets such as template images and deliver them to agents (not granted to builtin roles by default, admin only)", Category: "script", Builtin: true},
	{Code: "workflows:view", Name: "View workflows", Description: "View the workflow list and details", Category: "workflow", Builtin: true},
	{Code: "workflows:run", Name: "Run workflows", Description: "Submit/cancel workflows", Category: "workflow", Builtin: true},
	{Code: "monitor:view", Name: "View monitoring", Description: "View live monitoring and screenshots", Category: "monitor", Builtin: true},
	{Code: "desktop:view", Name: "Desktop viewing", Description: "View an agent's desktop read-only (remote desktop pixel surface)", Category: "agent", Builtin: true},
	{Code: "desktop:control", Name: "Desktop control", Description: "Take over an agent's desktop keyboard and mouse (includes viewing)", Category: "agent", Builtin: true},
	{Code: "audit:view", Name: "View audit logs", Description: "View login/operation audit logs", Category: "admin", Builtin: true},
	{Code: "settings:view", Name: "View settings", Description: "Read system settings", Category: "settings", Builtin: true},
	{Code: "settings:edit", Name: "Edit settings", Description: "Update system settings", Category: "settings", Builtin: true},
	{Code: "debugger:use", Name: "Debugger", Description: "Use the Lua debugger", Category: "debugger", Builtin: true},
}

// builtinRoles is the set of builtin roles and their permission codes
var builtinRoles = []struct {
	Role  models.Role
	Codes []string
}{
	{
		Role:  models.Role{Code: AdminRole, Name: "Administrator", Description: "Superuser with all permissions", Builtin: true},
		Codes: allPermissionCodes(),
	},
	{
		Role:  models.Role{Code: "operator", Name: "Operator", Description: "Can run scripts/workflows and view monitoring", Builtin: true},
		Codes: []string{"agents:view", "agents:manage", "scripts:view", "scripts:edit", "scripts:run", "workflows:view", "workflows:run", "monitor:view", "desktop:view", "desktop:control", "audit:view", "settings:view"},
	},
	{
		Role:  models.Role{Code: "viewer", Name: "Read-only user", Description: "View-only permissions", Builtin: true},
		Codes: []string{"agents:view", "scripts:view", "workflows:view", "monitor:view", "desktop:view", "audit:view", "settings:view"},
	},
}

func allPermissionCodes() []string {
	codes := make([]string, 0, len(builtinPermissions)+1)
	codes = append(codes, Wildcard)
	for _, p := range builtinPermissions {
		codes = append(codes, p.Code)
	}
	return codes
}

// Seed seeds builtin permissions and roles. It is idempotent: existing entries are skipped;
// missing entries in the permission catalog are filled in.
func Seed(db *gorm.DB) error {
	if db == nil {
		return errors.New("rbac: nil db")
	}

	// 1. permission catalog (use Find rather than First to avoid ErrRecordNotFound log noise)
	for _, p := range builtinPermissions {
		var existing models.Permission
		db.Where("code = ?", p.Code).Limit(1).Find(&existing)
		if existing.ID != 0 {
			if existing.Name == "" || existing.Category == "" {
				db.Model(&existing).Updates(map[string]any{"name": p.Name, "description": p.Description, "category": p.Category, "builtin": p.Builtin})
			}
			continue
		}
		perm := p
		perm.ID = 0
		if err := db.Create(&perm).Error; err != nil {
			return err
		}
	}

	// 2. roles + permission assignments
	for _, br := range builtinRoles {
		var role models.Role
		db.Where("code = ?", br.Role.Code).Limit(1).Find(&role)
		if role.ID == 0 {
			role = br.Role
			role.ID = 0
			if err := db.Create(&role).Error; err != nil {
				return err
			}
		} else if role.Name == "" {
			db.Model(&role).Updates(map[string]any{"name": br.Role.Name, "description": br.Role.Description, "builtin": true})
		}

		// sync permissions for builtin roles on every startup (keeps the catalog complete)
		if role.Builtin {
			var perms []models.Permission
			if err := db.Where("code IN ?", br.Codes).Find(&perms).Error; err != nil {
				return err
			}
			if err := db.Model(&role).Association("Permissions").Replace(&perms); err != nil {
				return err
			}
		}
	}

	return nil
}

// IsAdmin reports whether a role code is the superuser
func IsAdmin(roleCode string) bool {
	return strings.EqualFold(strings.TrimSpace(roleCode), AdminRole)
}

// RolePermissionCodes resolves the permission codes held by a role. admin resolves directly to
// the wildcard; an unknown role resolves to empty.
func RolePermissionCodes(db *gorm.DB, roleCode string) ([]string, error) {
	if IsAdmin(roleCode) {
		return []string{Wildcard}, nil
	}
	var role models.Role
	result := db.Preload("Permissions").Where("code = ?", roleCode).Limit(1).Find(&role)
	if result.Error != nil {
		return nil, result.Error
	}
	if role.ID == 0 {
		return nil, nil
	}
	return role.PermissionCodes(), nil
}

// UserPermissionCodes resolves a user's permission codes (via their role). An unknown or
// inactive user resolves to empty.
func UserPermissionCodes(db *gorm.DB, userID uint) ([]string, error) {
	var user models.User
	result := db.Select("id, role, active").Where("id = ?", userID).Limit(1).Find(&user)
	if result.Error != nil {
		return nil, result.Error
	}
	if user.ID == 0 || !user.Active {
		return nil, nil
	}
	return RolePermissionCodes(db, user.Role)
}

// HasPermission reports whether a user holds the given permission. admin and the "*"
// wildcard are allowed through.
func HasPermission(db *gorm.DB, userID uint, required string) (bool, error) {
	codes, err := UserPermissionCodes(db, userID)
	if err != nil {
		return false, err
	}
	required = strings.TrimSpace(required)
	for _, c := range codes {
		if c == Wildcard || strings.EqualFold(c, required) {
			return true, nil
		}
	}
	return false, nil
}

// EnsureRoleExists verifies that a role code exists in the roles table (used to validate the
// Role field when creating/updating users)
func EnsureRoleExists(db *gorm.DB, roleCode string) (bool, error) {
	if IsAdmin(roleCode) {
		return true, nil
	}
	var count int64
	if err := db.Model(&models.Role{}).Where("code = ?", roleCode).Count(&count).Error; err != nil {
		return false, err
	}
	return count > 0, nil
}
