package models

import (
	"time"

	"gorm.io/gorm"
)

// Vault (Wingman's implementation of cockpit's password-box pattern, 2026-10-03):
// remote desktop credentials are encrypted per user at rest and fetched automatically on
// connect — eliminating the pain of typing passwords every time.
//
// Encryption structure (master-password-derived key, no plaintext persisted):
//
//	master password ──PBKDF2-HMAC-SHA256(salt, 600k)──▶ KEK
//	random 32B DEK ──AES-256-GCM(KEK)──▶ WrappedKey (persisted)
//	credential Password/PrivateKey ──AES-256-GCM(DEK)──▶ ciphertext (persisted)
//
// The DEK resides in server memory only while unlocked (auto-relocks after an idle timeout);
// the master password and DEK are never persisted. Forgetting the master password means the
// vault is unrecoverable (a design property, not a bug).
// Difference from cockpit: cockpit encrypts stored ciphertext with a server-level env key,
// while this implementation derives it from the user's master password — even if server
// storage is exfiltrated, the credentials cannot be decrypted.

// VaultMaster per-user vault master record (at most one row per user): master-password
// derivation parameters + wrapped DEK. No plaintext digest of the master password is stored —
// unlocking means unwrapping WrappedKey; a GCM authentication-tag failure means a wrong
// password (AEAD inherently resists wrong passwords and tampering).
type VaultMaster struct {
	gorm.Model
	// UserID owning user (one vault per user, unique)
	UserID uint `gorm:"uniqueIndex;not null" json:"userId"`
	// KDFSalt PBKDF2 salt (hex)
	KDFSalt string `gorm:"size:64;not null" json:"-"`
	// KDFIterations PBKDF2 iteration count (persisted so old records remain valid when the count is raised)
	KDFIterations int `gorm:"not null" json:"-"`
	// WrappedKey DEK wrapped by the KEK (hex: nonce‖ciphertext, AES-256-GCM)
	WrappedKey string `gorm:"size:256;not null" json:"-"`
}

func (VaultMaster) TableName() string { return "vault_masters" }

// RemoteCredential one stored credential. At most one set per (user, agent, protocol, port)
// (auto-fetched by target tuple on connect — this is the implementation of "don't type it every
// time"); the label lets the management UI identify it. Ciphertext fields are never JSON-serialized;
// the list API returns metadata only.
type RemoteCredential struct {
	gorm.Model
	// Four-column composite unique: one set per user per target; repeated saves are treated as updates
	UserID   uint   `gorm:"uniqueIndex:idx_remote_cred_target" json:"-"`
	AgentID  string `gorm:"size:128;uniqueIndex:idx_remote_cred_target" json:"agentId"`
	Protocol string `gorm:"size:16;uniqueIndex:idx_remote_cred_target" json:"protocol"` // rdp/vnc/ssh
	// Port agent-side port (normalized to the protocol default before insert; 0 never occurs)
	Port int `gorm:"uniqueIndex:idx_remote_cred_target" json:"port"`
	// Label label (display name in the management UI, e.g. "Workstation RDP")
	Label string `gorm:"size:128" json:"label"`
	// Username / Domain plaintext metadata (non-secret; only the password is secret)
	Username string `gorm:"size:255" json:"username"`
	Domain   string `gorm:"size:255" json:"domain,omitempty"`
	// PasswordEnc / PrivateKeyEnc AES-GCM(DEK) ciphertext (hex: nonce‖ciphertext)
	PasswordEnc   string `gorm:"type:text" json:"-"`
	PrivateKeyEnc string `gorm:"type:text" json:"-"`
	// HasPassword / HasSecret list-view flags (ciphertext present without exposing content)
	HasPassword bool `json:"hasPassword"`
	HasSecret   bool `json:"hasSecret"` // either password or private key exists

	CreatedAt time.Time `json:"createdAt"`
	UpdatedAt time.Time `json:"updatedAt"`
}

func (RemoteCredential) TableName() string { return "remote_credentials" }
