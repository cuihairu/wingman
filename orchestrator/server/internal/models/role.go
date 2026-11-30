package models

import (
	"gorm.io/gorm"
)

// Permission definition (in resource:action form, e.g. "users:manage", "scripts:run")
type Permission struct {
	gorm.Model
	Code        string `gorm:"uniqueIndex;not null" json:"code"`
	Name        string `json:"name"`
	Description string `json:"description"`
	Category    string `gorm:"index" json:"category"`
	Builtin     bool   `gorm:"default:false" json:"builtin"`
}

// Role role
type Role struct {
	gorm.Model
	Code        string       `gorm:"uniqueIndex;not null" json:"code"`
	Name        string       `json:"name"`
	Description string       `json:"description"`
	Builtin     bool         `gorm:"default:false" json:"builtin"`
	Permissions []Permission `gorm:"many2many:role_permissions;" json:"permissions"`
}

// PermissionCodes returns the role's permission code set (used for authorization and delivery to the frontend)
func (r *Role) PermissionCodes() []string {
	codes := make([]string, 0, len(r.Permissions))
	for _, p := range r.Permissions {
		if p.Code != "" {
			codes = append(codes, p.Code)
		}
	}
	return codes
}

// LoadRolePermissions fills a role's permission list (so callers don't have to repeat Preload)
func LoadRolePermissions(db *gorm.DB, role *Role) error {
	return db.Model(role).Association("Permissions").Find(&role.Permissions)
}
