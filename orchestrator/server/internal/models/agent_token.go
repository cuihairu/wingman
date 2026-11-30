package models

import (
	"time"

	"gorm.io/gorm"
)

// AgentToken per-agent registration token (A3-P2 security evolution: the token moves into the DB,
// the Dashboard creates/revokes, register validates + audits it to the DB; docs/agent-token-auth-design.md §6.2).
//
// It coexists as a second source with the P1 environment-variable whitelist (WINGMAN_AGENT_TOKENS): a hit on either grants access;
// during migration the env acts as a fallback, and once env is cleared this becomes a pure DB management plane (evolution only adds, never changes).
// The plaintext token is returned only once at creation; only the sha256 hash is stored in the DB.
type AgentToken struct {
	gorm.Model
	// Label management-plane display name (e.g. "pixel-8 real device"), human-readable only, not used in validation.
	Label string `gorm:"size:128;not null" json:"label"`
	// TokenHash sha256 hex (64 characters); uniqueIndex prevents duplicate issuance.
	TokenHash string `gorm:"size:64;uniqueIndex;not null" json:"-"`
	// Prefix plaintext prefix (wt_ + first 6 characters), used for list display, does not leak the full token.
	Prefix string `gorm:"size:12;not null" json:"prefix"`
	// AgentID binds an agentId; empty string = any agent (shared token).
	AgentID string `gorm:"size:128;index;default:''" json:"agentId"`
	// CreatedBy creator (Dashboard username), for auditing.
	CreatedBy string `gorm:"size:128;not null;default:''" json:"createdBy"`
	// RevokedAt revocation time; nil = valid.
	RevokedAt *time.Time `json:"revokedAt,omitempty"`
	// LastSeenAt the time of the most recent successful validation (updated on register success).
	LastSeenAt *time.Time `json:"lastSeenAt,omitempty"`
}
