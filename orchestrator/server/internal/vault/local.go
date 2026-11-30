package vault

import (
	"fmt"
	"strings"
	"sync"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/security"
	"gorm.io/gorm"
)

// LocalProvider is the default implementation (encryption structure described in the header
// comment of models/vault.go): the user's master password derives a KEK via PBKDF2 that wraps
// a per-user DEK; credentials are encrypted with the DEK in the server's main DB, and the DEK
// resides in this process's memory only while unlocked (automatic lock on idle TTL). Self-hosted
// with zero external dependencies. The cryptographic primitives (PBKDF2 / AES-256-GCM) live in
// internal/security — this type is their only wiring point (session semantics and key policy
// are not scattered into callers).
type LocalProvider struct {
	db  *gorm.DB
	ttl time.Duration

	mu       sync.Mutex
	sessions map[uint]*localSession
}

// localSession is one unlocked state (DEK + idle expiry).
type localSession struct {
	dek       []byte
	expiresAt time.Time
}

// LocalName is the registration name of the local encrypted implementation (the default value
// of WINGMAN_VAULT_PROVIDER).
const LocalName = "local"

// MinMasterLen is the minimum master password length (first layer of weak-password defense;
// the KDF round count resists offline brute force).
const MinMasterLen = 8

// defaultSessionTTL is the unlock residency duration (idle timing: refreshed on each use or
// management operation). Expiry auto-locks = the automated equivalent of "lock vault"; manual
// lock is always available. Overridden by SESSION_TTL in the config section.
const defaultSessionTTL = 30 * time.Minute

func init() { Register(LocalName, NewLocal) }

// NewLocal constructs the local implementation. Config section: SESSION_TTL overrides the idle
// lock duration (time.ParseDuration, must be > 0; an invalid value is an error — a config error
// fails at startup rather than silently falling back to the default).
func NewLocal(opts Options) (Provider, error) {
	if opts.DB == nil {
		return nil, fmt.Errorf("local vault requires db")
	}
	ttl := defaultSessionTTL
	if raw := strings.TrimSpace(opts.Config["SESSION_TTL"]); raw != "" {
		d, err := time.ParseDuration(raw)
		if err != nil || d <= 0 {
			return nil, fmt.Errorf("local vault: bad SESSION_TTL %q", raw)
		}
		ttl = d
	}
	return &LocalProvider{db: opts.DB, ttl: ttl, sessions: map[uint]*localSession{}}, nil
}

// Name implements Provider.
func (p *LocalProvider) Name() string { return LocalName }

// ---------- Unlock sessions (instance-local; a process restart naturally locks everything) ----------

// keepAlive uses and refreshes the idle TTL; expired sessions are lazily cleaned up. Returns
// nil when not unlocked.
func (p *LocalProvider) keepAlive(userID uint) []byte {
	p.mu.Lock()
	defer p.mu.Unlock()
	s, ok := p.sessions[userID]
	if !ok {
		return nil
	}
	if time.Now().After(s.expiresAt) {
		delete(p.sessions, userID) // lazy cleanup on expiry
		return nil
	}
	s.expiresAt = time.Now().Add(p.ttl)
	return s.dek
}

// storeSession registers an unlocked state.
func (p *LocalProvider) storeSession(userID uint, dek []byte) {
	p.mu.Lock()
	defer p.mu.Unlock()
	p.sessions[userID] = &localSession{dek: dek, expiresAt: time.Now().Add(p.ttl)}
}

// ---------- Status / master password lifecycle ----------

// Status implements Provider.
func (p *LocalProvider) Status(userID uint) (MasterStatus, error) {
	var master models.VaultMaster
	configed := p.db.Where("user_id = ?", userID).First(&master).Error == nil
	st := MasterStatus{Configured: configed, AutoLockAfterS: int(p.ttl.Seconds())}
	if p.keepAlive(userID) != nil {
		st.Unlocked = true
		p.mu.Lock()
		if s, ok := p.sessions[userID]; ok {
			st.UnlockedUntil = s.expiresAt.UTC().Format(time.RFC3339)
		}
		p.mu.Unlock()
	}
	return st, nil
}

// Setup implements Provider.
func (p *LocalProvider) Setup(userID uint, masterPassword string) (time.Time, error) {
	if len(masterPassword) < MinMasterLen {
		return time.Time{}, ErrWeakMaster
	}
	var exist models.VaultMaster
	if p.db.Where("user_id = ?", userID).First(&exist).Error == nil {
		return time.Time{}, ErrAlreadyConfigured
	}
	salt, err := security.VaultGenerateSalt()
	if err != nil {
		return time.Time{}, fmt.Errorf("generate salt: %w", err)
	}
	kek, err := security.VaultDeriveKey(masterPassword, salt, security.VaultKDFIterations)
	if err != nil {
		return time.Time{}, fmt.Errorf("derive kek: %w", err)
	}
	dek, err := security.VaultGenerateDEK()
	if err != nil {
		return time.Time{}, fmt.Errorf("generate dek: %w", err)
	}
	wrapped, err := security.VaultWrapKey(kek, dek)
	if err != nil {
		return time.Time{}, fmt.Errorf("wrap dek: %w", err)
	}
	if err := p.db.Create(&models.VaultMaster{
		UserID: userID, KDFSalt: salt,
		KDFIterations: security.VaultKDFIterations, WrappedKey: wrapped,
	}).Error; err != nil {
		return time.Time{}, fmt.Errorf("save master: %w", err)
	}
	// Setup unlocks: the user just proved knowledge of the master password, no need to enter
	// it again immediately
	p.storeSession(userID, dek)
	return time.Now().Add(p.ttl), nil
}

// Unlock implements Provider.
func (p *LocalProvider) Unlock(userID uint, masterPassword string) (time.Time, error) {
	var master models.VaultMaster
	if p.db.Where("user_id = ?", userID).First(&master).Error != nil {
		return time.Time{}, ErrNotConfigured // no "unlock" before setup; run setup first
	}
	kek, err := security.VaultDeriveKey(masterPassword, master.KDFSalt, master.KDFIterations)
	if err != nil {
		return time.Time{}, fmt.Errorf("derive kek: %w", err)
	}
	dek, err := security.VaultUnwrapKey(kek, master.WrappedKey)
	if err != nil {
		// GCM authentication failure = wrong password (or tampered ciphertext, indistinguishable
		// under AEAD)
		return time.Time{}, ErrWrongMaster
	}
	p.storeSession(userID, dek)
	return time.Now().Add(p.ttl), nil
}

// ChangePassword implements Provider. Changing the password only re-wraps the DEK (the DEK is
// unchanged, so all stored ciphertext remains valid); the salt is rotated as well.
func (p *LocalProvider) ChangePassword(userID uint, currentPassword, newPassword string) error {
	if len(newPassword) < MinMasterLen {
		return ErrWeakMaster
	}
	var master models.VaultMaster
	if p.db.Where("user_id = ?", userID).First(&master).Error != nil {
		return ErrNotConfigured
	}
	kek, err := security.VaultDeriveKey(currentPassword, master.KDFSalt, master.KDFIterations)
	if err != nil {
		return fmt.Errorf("derive kek: %w", err)
	}
	dek, err := security.VaultUnwrapKey(kek, master.WrappedKey)
	if err != nil {
		return ErrWrongCurrent
	}
	salt, err := security.VaultGenerateSalt()
	if err != nil {
		return fmt.Errorf("generate salt: %w", err)
	}
	newKek, err := security.VaultDeriveKey(newPassword, salt, security.VaultKDFIterations)
	if err != nil {
		return fmt.Errorf("derive kek: %w", err)
	}
	wrapped, err := security.VaultWrapKey(newKek, dek)
	if err != nil {
		return fmt.Errorf("wrap dek: %w", err)
	}
	master.KDFSalt = salt
	master.KDFIterations = security.VaultKDFIterations
	master.WrappedKey = wrapped
	if err := p.db.Save(&master).Error; err != nil {
		return fmt.Errorf("save master: %w", err)
	}
	p.storeSession(userID, dek) // changing the password extends the unlock (new password just proven)
	return nil
}

// Lock implements Provider (idempotent).
func (p *LocalProvider) Lock(userID uint) bool {
	p.mu.Lock()
	defer p.mu.Unlock()
	_, was := p.sessions[userID]
	delete(p.sessions, userID)
	return was
}

// ---------- Credential entries ----------

// entryMetaOf maps a stored row to the metadata view.
func entryMetaOf(cr models.RemoteCredential) EntryMeta {
	return EntryMeta{
		ID: cr.ID, AgentID: cr.AgentID, Protocol: cr.Protocol, Port: cr.Port,
		Label: cr.Label, Username: cr.Username, Domain: cr.Domain,
		HasPassword: cr.PasswordEnc != "",
		HasSecret:   cr.PasswordEnc != "" || cr.PrivateKeyEnc != "",
		UpdatedAt:   cr.UpdatedAt,
	}
}

// List implements Provider.
func (p *LocalProvider) List(userID uint) ([]EntryMeta, error) {
	var creds []models.RemoteCredential
	if err := p.db.Where("user_id = ?", userID).Order("updated_at DESC").Find(&creds).Error; err != nil {
		return nil, fmt.Errorf("list credentials: %w", err)
	}
	out := make([]EntryMeta, 0, len(creds))
	for _, cr := range creds {
		out = append(out, entryMetaOf(cr))
	}
	return out, nil
}

// Upsert implements Provider. Leaving secret fields empty keeps the old value (changing a label
// does not require re-entering the password).
func (p *LocalProvider) Upsert(userID uint, entry Entry) (EntryMeta, bool, error) {
	dek := p.keepAlive(userID)
	if dek == nil {
		return EntryMeta{}, false, ErrLocked
	}
	var cred models.RemoteCredential
	err := p.db.Where("user_id = ? AND agent_id = ? AND protocol = ? AND port = ?",
		userID, entry.AgentID, entry.Protocol, entry.Port).First(&cred).Error
	exists := err == nil
	if !exists && entry.Password == "" && entry.PrivateKey == "" {
		return EntryMeta{}, false, ErrNeedSecret
	}

	cred.UserID = userID
	cred.AgentID = entry.AgentID
	cred.Protocol = entry.Protocol
	cred.Port = entry.Port
	cred.Label = entry.Label
	cred.Username = entry.Username
	cred.Domain = entry.Domain
	if entry.Password != "" {
		enc, err := security.VaultEncryptString(dek, entry.Password)
		if err != nil {
			return EntryMeta{}, false, fmt.Errorf("encrypt password: %w", err)
		}
		cred.PasswordEnc = enc
	}
	if entry.PrivateKey != "" {
		enc, err := security.VaultEncryptString(dek, entry.PrivateKey)
		if err != nil {
			return EntryMeta{}, false, fmt.Errorf("encrypt private key: %w", err)
		}
		cred.PrivateKeyEnc = enc
	}
	if err := p.db.Save(&cred).Error; err != nil {
		return EntryMeta{}, false, fmt.Errorf("save credential: %w", err)
	}
	return entryMetaOf(cred), !exists, nil
}

// Delete implements Provider (ownership check: entries not belonging to the user are treated
// as not found).
func (p *LocalProvider) Delete(userID uint, entryID uint) error {
	if p.keepAlive(userID) == nil {
		return ErrLocked
	}
	res := p.db.Where("user_id = ? AND id = ?", userID, entryID).Delete(&models.RemoteCredential{})
	if res.Error != nil {
		return fmt.Errorf("delete credential: %w", res.Error)
	}
	if res.RowsAffected == 0 {
		return ErrNotFound
	}
	return nil
}

// exportEntry is the shape of an entry in the export bundle (aligned with the wingman-vault-v1
// format).
type exportEntry struct {
	AgentID       string `json:"agentId"`
	Protocol      string `json:"protocol"`
	Port          int    `json:"port"`
	Label         string `json:"label"`
	Username      string `json:"username"`
	Domain        string `json:"domain,omitempty"`
	PasswordEnc   string `json:"passwordEnc,omitempty"`
	PrivateKeyEnc string `json:"privateKeyEnc,omitempty"`
}

// Export implements Provider. It exports a ciphertext bundle encrypted with the master
// password (KDF parameters + wrapped DEK + entry ciphertext), restorable with the master
// password in the future — plaintext is never exported (privacy by default).
func (p *LocalProvider) Export(userID uint) (map[string]any, error) {
	if p.keepAlive(userID) == nil {
		return nil, ErrLocked
	}
	var master models.VaultMaster
	if p.db.Where("user_id = ?", userID).First(&master).Error != nil {
		return nil, ErrNotConfigured
	}
	var creds []models.RemoteCredential
	if err := p.db.Where("user_id = ?", userID).Find(&creds).Error; err != nil {
		return nil, fmt.Errorf("load credentials: %w", err)
	}
	entries := make([]exportEntry, 0, len(creds))
	for _, cr := range creds {
		entries = append(entries, exportEntry{
			AgentID: cr.AgentID, Protocol: cr.Protocol, Port: cr.Port, Label: cr.Label,
			Username: cr.Username, Domain: cr.Domain,
			PasswordEnc: cr.PasswordEnc, PrivateKeyEnc: cr.PrivateKeyEnc,
		})
	}
	return map[string]any{
		"format": "wingman-vault-v1",
		"kdf": map[string]any{
			"salt":        master.KDFSalt,
			"iterations":  master.KDFIterations,
			"wrapped_key": master.WrappedKey,
		},
		"credentials": entries,
		"exportedAt":  time.Now().UTC().Format(time.RFC3339),
	}, nil
}

// ---------- Connection shortcut (injected at Guacamole ticket issuance in guacamole.go) ----------

// DefaultProtocolPort is the default port for a protocol. The local store normalizes to the
// default port before saving (and uses it for lookup fallback), so one table serves both places;
// coverage matches the protocols guacd supports.
func DefaultProtocolPort(protocol string) int {
	switch protocol {
	case "rdp":
		return 3389
	case "vnc":
		return 5900
	case "ssh":
		return 22
	}
	return 0
}

// Lookup implements Provider.
func (p *LocalProvider) Lookup(userID uint, agentID, protocol string, port int) (string, string, string, error) {
	dek := p.keepAlive(userID)
	if dek == nil {
		return "", "", "", ErrLocked
	}
	if port <= 0 {
		port = DefaultProtocolPort(protocol)
	}
	// Exact port first; if no entry is found for a non-default port, fall back to the default
	// port entry (the save side normalizes before storing, so the two forms are normally the same
	// row — the fallback covers "saved with default port, connected with an explicit same-value
	// port")
	var cred models.RemoteCredential
	if p.db.Where("user_id = ? AND agent_id = ? AND protocol = ? AND port = ?",
		userID, agentID, protocol, port).First(&cred).Error != nil {
		if port == DefaultProtocolPort(protocol) ||
			p.db.Where("user_id = ? AND agent_id = ? AND protocol = ? AND port = ?",
				userID, agentID, protocol, DefaultProtocolPort(protocol)).First(&cred).Error != nil {
			return "", "", "", ErrNotFound
		}
	}
	password := ""
	if cred.PasswordEnc != "" {
		pw, err := security.VaultDecryptString(dek, cred.PasswordEnc)
		if err != nil {
			return "", "", "", ErrDecrypt
		}
		password = pw
	}
	return cred.Username, password, cred.Domain, nil
}
