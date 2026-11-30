// Package vault provides the key vault provider abstraction (root todo.md 2026-10-11:
// unified VaultProvider interface + pluggable implementations). Unlock/read/write/list/delete/
// export/connection lookup are unified behind one interface; encryption at rest (KDF, master
// password derivation, DEK wrapping) and unlock session semantics (resident TTL, automatic
// lock on idle) are contained within each provider implementation, not scattered into the
// HTTP adapter layer.
//
// Division of responsibilities (the adapter lives in handlers/vault.go):
//   - provider implementations handle: master password policy (minimum length, etc.),
//     encryption and persistence, unlock sessions, export format, target credential lookup;
//   - HTTP adapter handles: request shape validation (non-empty, protocol whitelist, port
//     normalization, explicit export confirmation), auditing (all recorded uniformly via
//     WriteAuditLog; providers do not record again), and sentinel error → HTTP status code
//     mapping.
//
// All consumers (including Guacamole ticket injection) reach the active implementation
// through vault.Active(); changing only the config (WINGMAN_VAULT_PROVIDER) swaps the
// implementation with zero changes to business code.
//
// Hard rule (root todo.md): unlock passwords and plaintext credentials must never appear in
// logs or error messages — all sentinel errors in this package use static text; implementations
// must not carry passwords/plaintext into any error.
package vault

import (
	"errors"
	"time"
)

// Provider is the unified key vault interface. Implementations must satisfy:
//   - unlock session semantics after Setup: a successful unlock stays resident (automatically
//     locks when the idle TTL expires, with the timer refreshed on every use/management op);
//     Lock is idempotent;
//   - key policy: too-short master password returns ErrWeakMaster; when unconfigured Unlock
//     returns ErrNotConfigured and a repeated Setup returns ErrAlreadyConfigured;
//   - Upsert normalizes by (agentID, protocol, port); leaving secret fields empty keeps old values;
//   - hard rule: passwords/plaintext must never appear in errors, logs, or audit records.
type Provider interface {
	// Name is the registration name (the value of WINGMAN_VAULT_PROVIDER).
	Name() string

	// Status is the configuration/unlock state (used by the front-end dialog probe; leaks no secrets).
	Status(userID uint) (MasterStatus, error)

	// Setup sets the master password for the first time; returns the unlock expiry (setup unlocks).
	Setup(userID uint, masterPassword string) (unlockedUntil time.Time, err error)

	// Unlock verifies the master password and enters the unlocked state; returns the unlock expiry.
	Unlock(userID uint, masterPassword string) (unlockedUntil time.Time, err error)

	// ChangePassword changes the master password (requires the current one); stored ciphertext
	// remains valid under the new password.
	ChangePassword(userID uint, currentPassword, newPassword string) error

	// Lock immediately locks back (discards the resident session). Returns whether it was
	// previously unlocked.
	Lock(userID uint) bool

	// List returns credential metadata (no ciphertext, no plaintext).
	List(userID uint) ([]EntryMeta, error)

	// Upsert saves/updates one credential; returns the stored metadata and "whether newly created".
	Upsert(userID uint, entry Entry) (meta EntryMeta, updated bool, err error)

	// Delete removes one credential (ownership check: entries not belonging to the user are
	// treated as not found).
	Delete(userID uint, entryID uint) error

	// Export exports the ciphertext bundle (implementation-defined format; implementations must
	// guarantee plaintext is never exported).
	Export(userID uint) (map[string]any, error)

	// Lookup is the connection shortcut: fetches and decrypts the credential for a target (must
	// already be unlocked). Plaintext is handed to the ticket issuer only at this moment;
	// implementations must not additionally log it.
	Lookup(userID uint, agentID, protocol string, port int) (username, password, domain string, err error)
}

// MasterStatus is the state view (the contract for HandleStatus and front-end probing).
type MasterStatus struct {
	Configured bool `json:"configured"`
	Unlocked   bool `json:"unlocked"`
	// UnlockedUntil is the unlock expiry (RFC3339); empty when locked.
	UnlockedUntil string `json:"unlockedUntil,omitempty"`
	// AutoLockAfterS is the idle auto-lock duration (seconds), used by the front-end countdown.
	AutoLockAfterS int `json:"autoLockAfterS"`
}

// EntryMeta is credential metadata (the view returned by list/save; no ciphertext, no plaintext).
type EntryMeta struct {
	ID          uint      `json:"id"`
	AgentID     string    `json:"agentId"`
	Protocol    string    `json:"protocol"`
	Port        int       `json:"port"`
	Label       string    `json:"label"`
	Username    string    `json:"username"`
	Domain      string    `json:"domain,omitempty"`
	HasPassword bool      `json:"hasPassword"`
	HasSecret   bool      `json:"hasSecret"`
	UpdatedAt   time.Time `json:"updatedAt"`
}

// Entry is the save-side form. Leaving Password/PrivateKey empty keeps the old value
// (the "change label" path).
type Entry struct {
	AgentID    string
	Protocol   string
	Port       int
	Label      string
	Username   string
	Domain     string
	Password   string
	PrivateKey string
}

// Semantic errors (the HTTP adapter maps these to status codes; the text is also the API error
// field and stays compatible with existing front-end recognition — e.g. substring matching on
// "vault locked" / "not configured").
var (
	// ErrAlreadyConfigured is a repeated Setup (409).
	ErrAlreadyConfigured = errors.New("vault already configured")
	// ErrNotConfigured means no master password has been set (409).
	ErrNotConfigured = errors.New("vault not configured")
	// ErrWrongMaster means the unlock password is wrong (401; under AEAD this is
	// indistinguishable from tampered ciphertext, implementations fold both into this error
	// to avoid giving attackers a distinguishing channel).
	ErrWrongMaster = errors.New("master password incorrect")
	// ErrWrongCurrent means the current password is wrong when changing it (401).
	ErrWrongCurrent = errors.New("current master password incorrect")
	// ErrWeakMaster means the master password does not meet the implementation's strength
	// policy (400).
	ErrWeakMaster = errors.New("master password must be at least 8 characters")
	// ErrNeedSecret means no secret field was provided for a new entry (400).
	ErrNeedSecret = errors.New("password or privateKey required for new entry")
	// ErrLocked means the vault is locked (423).
	ErrLocked = errors.New("vault locked")
	// ErrNotFound means the target credential does not exist (404).
	ErrNotFound = errors.New("credential not found")
	// ErrDecrypt means ciphertext could not be decrypted on use (500; in theory only when the
	// DB was hand-edited or the DEK was rotated).
	ErrDecrypt = errors.New("failed to decrypt saved credential")
)
