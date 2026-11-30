package models

import (
	"time"

	"gorm.io/gorm"
)

// User user model
type User struct {
	gorm.Model
	Username    string     `gorm:"uniqueIndex;not null" json:"username"`
	Password    string     `gorm:"not null" json:"-"`
	Role        string     `gorm:"default:user;index" json:"role"`
	Active      bool       `json:"active"`
	Nickname    string     `json:"nickname"`
	Email       string     `json:"email"`
	Phone       string     `json:"phone"`
	Avatar      string     `gorm:"type:text" json:"avatar"`
	LastLoginAt *time.Time `json:"lastLoginAt"`
}

// SafeUser redacted user view (excludes the password)
type SafeUser struct {
	ID          uint   `json:"id"`
	Username    string `json:"username"`
	Nickname    string `json:"nickname"`
	DisplayName string `json:"displayName"`
	Email       string `json:"email"`
	Phone       string `json:"phone"`
	Avatar      string `json:"avatar"`
	Role        string `json:"role"`
	Active      bool   `json:"active"`
	CreatedAt   string `json:"createdAt"`
	UpdatedAt   string `json:"updatedAt"`
	LastLoginAt string `json:"lastLoginAt"`
}

// ToSafe returns the redacted view
func (u User) ToSafe() SafeUser {
	created := ""
	if !u.CreatedAt.IsZero() {
		created = u.CreatedAt.Format("2006-01-02 15:04:05")
	}
	updated := ""
	if !u.UpdatedAt.IsZero() {
		updated = u.UpdatedAt.Format("2006-01-02 15:04:05")
	}
	lastLogin := ""
	if u.LastLoginAt != nil && !u.LastLoginAt.IsZero() {
		lastLogin = u.LastLoginAt.Format("2006-01-02 15:04:05")
	}
	displayName := u.Nickname
	if displayName == "" {
		displayName = u.Username
	}
	return SafeUser{
		ID:          u.ID,
		Username:    u.Username,
		Nickname:    u.Nickname,
		DisplayName: displayName,
		Email:       u.Email,
		Phone:       u.Phone,
		Avatar:      u.Avatar,
		Role:        u.Role,
		Active:      u.Active,
		CreatedAt:   created,
		UpdatedAt:   updated,
		LastLoginAt: lastLogin,
	}
}

// Script script model
type Script struct {
	gorm.Model
	Name        string `gorm:"not null" json:"name"`
	Path        string `gorm:"not null" json:"path"`
	Description string `json:"description"`
	IsRunning   bool   `gorm:"default:false" json:"is_running"`
	Status      string `gorm:"default:stopped" json:"status"`
	// Sha256 version fingerprint of the current content (Sha256Of; updated on create/save, lazily backfilled in lists)
	Sha256 string `gorm:"size:64" json:"sha256"`
}

// Settings settings model
type Settings struct {
	gorm.Model
	Key   string `gorm:"uniqueIndex;not null" json:"key"`
	Value string `gorm:"type:text" json:"value"`
}

// ExecutionLog execution log
type ExecutionLog struct {
	gorm.Model
	ScriptID string `gorm:"index" json:"script_id"`
	Output   string `gorm:"type:text" json:"output"`
	Level    string `json:"level"`
}

// AuditLog stores operational audit events for dashboard views.
type AuditLog struct {
	gorm.Model
	Actor  string `gorm:"index" json:"actor"`
	Kind   string `gorm:"index;not null" json:"kind"`
	Target string `gorm:"index" json:"target"`
	Meta   string `gorm:"type:text" json:"meta"`
}

// Message stores in-app notifications for dashboard users.
type Message struct {
	gorm.Model
	Recipient string `gorm:"index" json:"recipient"`
	Title     string `gorm:"not null" json:"title"`
	Content   string `gorm:"type:text" json:"content"`
	Status    string `gorm:"index;default:unread" json:"status"`
	Category  string `gorm:"index" json:"category"`
	Source    string `json:"source"`
}

// MessageRead records that a user has read a message, used to implement per-user read state.
// This way, when a single broadcast message row (recipient='*') is shared by multiple users,
// each user's read state remains independent and is not contaminated.
type MessageRead struct {
	ID        uint      `gorm:"primaryKey" json:"id"`
	UserID    uint      `gorm:"index:idx_msgread_user,unique" json:"userId"`
	MessageID uint      `gorm:"index:idx_msgread_user,unique" json:"messageId"`
	CreatedAt time.Time `json:"createdAt"`
}

func (MessageRead) TableName() string { return "message_reads" }

// Feedback stores support and permission-request submissions.
type Feedback struct {
	gorm.Model
	Actor    string `gorm:"index" json:"actor"`
	Category string `gorm:"index" json:"category"`
	Content  string `gorm:"type:text;not null" json:"content"`
	Priority string `gorm:"index" json:"priority"`
	Source   string `json:"source"`
	Status   string `gorm:"index;default:open" json:"status"`
}

// AutoMigrate runs automatic migrations
func AutoMigrate(db *gorm.DB) error {
	return db.AutoMigrate(
		&User{},
		&Script{},
		&Settings{},
		&ExecutionLog{},
		&AuditLog{},
		&RemoteSessionAudit{},
		&Message{},
		&MessageRead{},
		&Feedback{},
		&Agent{},
		&Workflow{},
		&StepStatus{},
		&Execution{},
		&Role{},
		&Permission{},
		&VaultMaster{},
		&RemoteCredential{},
		&AgentToken{},
		&UpdateRelease{},
	)
}
