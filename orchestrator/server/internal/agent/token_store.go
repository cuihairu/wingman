package agent

import (
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/base64"
	"encoding/hex"
	"fmt"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"gorm.io/gorm"
)

// TokenStore DB access for per-agent registration tokens (A3-P2 security evolution,
// docs/agent-token-auth-design.md §6.2). The plaintext is returned only once by Create;
// only sha256 hashes are stored, and verification uses constant-time comparison
// (same approach as the P1 env allowlist).
type TokenStore struct {
	db *gorm.DB
}

// NewTokenStore creates a TokenStore backed by the given gorm DB.
func NewTokenStore(db *gorm.DB) *TokenStore {
	return &TokenStore{db: db}
}

// TokenPrefix plaintext token prefix, keeping the wt_ form from P1.
const TokenPrefix = "wt_"

// Create issues a new token: the plaintext appears only in the return value (the caller is
// responsible for handing it to the creator); a sha256 hash is persisted. When agentID is
// non-empty the token is bound to that agent.
func (s *TokenStore) Create(label, agentID, actor string) (string, *models.AgentToken, error) {
	raw := make([]byte, 32)
	if _, err := rand.Read(raw); err != nil {
		return "", nil, fmt.Errorf("generate token: %w", err)
	}
	plain := TokenPrefix + base64.RawURLEncoding.EncodeToString(raw)
	sum := sha256.Sum256([]byte(plain))

	rec := &models.AgentToken{
		Label:     label,
		TokenHash: hex.EncodeToString(sum[:]),
		Prefix:    plain[:len(TokenPrefix)+6],
		AgentID:   agentID,
		CreatedBy: actor,
	}
	if err := s.db.Create(rec).Error; err != nil {
		return "", nil, fmt.Errorf("save token: %w", err)
	}
	return plain, rec, nil
}

// Verify checks a plaintext token: constant-time hash comparison against non-revoked records;
// on a match, the agentId binding is checked (non-empty binding that does not match → reject).
// A match refreshes LastSeenAt. Returns false when no valid token exists in the DB — whether
// to enable the DB source is decided by the caller (listener).
func (s *TokenStore) Verify(token, agentID string) (*models.AgentToken, bool) {
	if token == "" {
		return nil, false
	}
	sum := sha256.Sum256([]byte(token))
	want := hex.EncodeToString(sum[:])

	var rec models.AgentToken
	err := s.db.Where("token_hash = ? AND revoked_at IS NULL", want).
		First(&rec).Error
	if err != nil {
		return nil, false
	}
	if rec.AgentID != "" && rec.AgentID != agentID {
		return nil, false
	}

	now := time.Now()
	_ = s.db.Model(&rec).Update("last_seen_at", &now).Error
	return &rec, true
}

// VerifyHMAC challenge-response verification (§6.1): the agent signs the nonce with
// HMAC-SHA256 using sha256hex(token) as the key, identical to the stored TokenHash column —
// the server verifies without holding the plaintext. Constant-time comparison against each
// valid record; on a match, checks the agentId binding and refreshes LastSeenAt (same
// finishing behavior as Verify).
func (s *TokenStore) VerifyHMAC(macHex, nonceHex, agentID string) (*models.AgentToken, bool) {
	if macHex == "" || nonceHex == "" {
		return nil, false
	}
	var recs []models.AgentToken
	if err := s.db.Where("revoked_at IS NULL").Find(&recs).Error; err != nil {
		return nil, false
	}
	for i := range recs {
		want := tokenMAC(recs[i].TokenHash, nonceHex)
		if subtle.ConstantTimeCompare([]byte(macHex), []byte(want)) != 1 {
			continue
		}
		if recs[i].AgentID != "" && recs[i].AgentID != agentID {
			return nil, false
		}
		now := time.Now()
		_ = s.db.Model(&recs[i]).Update("last_seen_at", &now).Error
		return &recs[i], true
	}
	return nil, false
}

// Revoke revokes a token (idempotent: an already-revoked token returns false without error).
func (s *TokenStore) Revoke(id uint) (bool, error) {
	res := s.db.Model(&models.AgentToken{}).
		Where("id = ? AND revoked_at IS NULL", id).
		Update("revoked_at", time.Now())
	return res.RowsAffected > 0, res.Error
}

// List returns all tokens (without hashes; AgentToken.TokenHash is hidden from JSON by json:"-").
func (s *TokenStore) List() ([]models.AgentToken, error) {
	var out []models.AgentToken
	err := s.db.Order("created_at desc").Find(&out).Error
	return out, err
}

// AnyExists reports whether any token record exists (including revoked ones); the listener
// uses it to decide whether the DB source is enabled. Note the criterion is "issued records",
// not "valid tokens" — after the last token is revoked, auth must stay enabled (fail-closed),
// otherwise revocation would open the door — a security regression.
func (s *TokenStore) AnyExists() (bool, error) {
	var n int64
	err := s.db.Model(&models.AgentToken{}).Count(&n).Error
	return n > 0, err
}
