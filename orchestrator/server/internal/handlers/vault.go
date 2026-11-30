package handlers

// Vault HTTP adapter layer. Encrypted storage and unlock sessions are implemented
// by the provider in internal/vault (default local: a master-password-derived KEK
// wraps a per-user DEK; while unlocked the DEK stays in memory only and auto-locks
// after 30 minutes idle; the implementation can be switched via WINGMAN_VAULT_PROVIDER).
// This layer handles three concerns uniformly, which provider implementations do
// not duplicate:
//   - Request shape validation (non-empty, protocol allow-list, port normalization,
//     explicit export confirmation);
//   - Auditing (WriteAuditLog, sensitive values never enter audits — see each handler);
//   - Provider sentinel error → HTTP status mapping (vaultErrStatus).
//
// Endpoint semantics (all under the desktop permission group, with login as the
// baseline):
//   GET  status                 configuration/unlock status (used by the dialog
//                                 probe, leaks no secrets)
//   POST setup                  first-time master password setup (409 if configured)
//   POST change-password        change master password (requires current password;
//                                 DEK unchanged, ciphertext untouched)
//   POST unlock / lock          unlock / lock (lock is idempotent)
//   GET  credentials            metadata list (no ciphertext; login is enough — the
//                                 dialog uses it to probe for "saved credentials",
//                                 which is exactly the login-only connection
//                                 convenience, the same trade-off as cockpit)
//   PUT  credentials            save/update (requires unlock; empty secret fields =
//                                 keep old values, i.e. the "label-only edit" path)
//   DELETE credentials/:id      delete (requires unlock)
//   GET  export?confirm=true    export ciphertext bundle (requires unlock + explicit
//                                 confirmation; contents are entirely master-password-
//                                 encrypted ciphertext, never plaintext — privacy default)
//
// The connection shortcut (useSaved) is injected into ticket issuance in guacamole.go
// (VaultLookupSaved); plaintext is decrypted into connect parameters only at that
// moment and is never returned to the browser or written to logs/audits.

import (
	"errors"
	"net/http"
	"reflect"
	"strconv"
	"strings"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/vault"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// VaultHandler serves the vault endpoints. The provider is fetched fresh per request
// (default vault.Active()) — config switches take effect immediately and endpoints
// and business code remain unaware of the implementation.
type VaultHandler struct {
	db *gorm.DB // audit persistence (audits are recorded centrally in the adapter; providers do not duplicate)
	// pick selects the provider source; defaults to vault.Active, replaceable in tests (unwired branch).
	pick func() vault.Provider
}

func NewVaultHandler(db *gorm.DB) *VaultHandler {
	return &VaultHandler{db: db, pick: vault.Active}
}

// vaultDeps performs common request preconditions: active provider + login state.
// If no provider is wired (missing at startup), return 500 instead of silently
// falling back to any default implementation.
func (h *VaultHandler) vaultDeps(c *gin.Context) (vault.Provider, uint, string, bool) {
	p := h.pick()
	if p == nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "vault provider not configured"})
		return nil, 0, "", false
	}
	userID, username, _ := middleware.GetCurrentUser(c)
	return p, userID, username, true
}

// ---------- Status / master password lifecycle ----------

// HandleStatus GET /api/remote/vault/status
// @Summary      Vault status
// @Description  Whether a master password is set and whether currently unlocked (including the idle auto-lock countdown baseline)
// @Tags         remote
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{}
// @Router       /remote/vault/status [get]
func (h *VaultHandler) HandleStatus(c *gin.Context) {
	p, userID, _, ok := h.vaultDeps(c)
	if !ok {
		return
	}
	st, err := p.Status(userID)
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to query vault status"})
		return
	}
	c.JSON(http.StatusOK, gin.H{"success": true, "data": st})
}

// HandleSetup POST /api/remote/vault/setup {masterPassword}
// @Summary      Set the vault master password for the first time
// @Description  Generates a KDF salt and random DEK, wraps the DEK with a master-password-derived KEK for storage; repeated setup returns 409
// @Tags         remote
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  object{masterPassword=string}  true  "Master password (>=8 characters)"
// @Success      200   {object}  map[string]interface{}
// @Failure      400   {object}  ErrorResponse
// @Failure      409   {object}  ErrorResponse
// @Router       /remote/vault/setup [post]
func (h *VaultHandler) HandleSetup(c *gin.Context) {
	p, userID, username, ok := h.vaultDeps(c)
	if !ok {
		return
	}
	var req struct {
		MasterPassword string `json:"masterPassword"`
	}
	if err := c.ShouldBindJSON(&req); err != nil || strings.TrimSpace(req.MasterPassword) == "" {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "masterPassword required"})
		return
	}
	until, err := p.Setup(userID, req.MasterPassword)
	switch {
	case err == nil:
	case errors.Is(err, vault.ErrWeakMaster), errors.Is(err, vault.ErrAlreadyConfigured):
		c.JSON(vaultErrStatus(err), gin.H{"success": false, "error": err.Error()})
		return
	default:
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to init vault"})
		return
	}
	WriteAuditLog(h.db, username, "vault.setup", strconv.FormatUint(uint64(userID), 10), nil)
	c.JSON(http.StatusOK, gin.H{"success": true, "data": gin.H{
		"unlockedUntil": until.UTC().Format(time.RFC3339),
	}})
}

// HandleChangePassword POST /api/remote/vault/change-password {currentPassword, newPassword}
// Password changes only rewrap the DEK in the provider (DEK unchanged → all stored
// ciphertext remains valid).
// @Summary      Change the vault master password
// @Description  Verifies the current password then rewraps the DEK with the new one; stored credential ciphertext is unaffected
// @Tags         remote
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  object{currentPassword=string,newPassword=string}  true  "Current and new master passwords"
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Router       /remote/vault/change-password [post]
func (h *VaultHandler) HandleChangePassword(c *gin.Context) {
	p, userID, username, ok := h.vaultDeps(c)
	if !ok {
		return
	}
	var req struct {
		CurrentPassword string `json:"currentPassword"`
		NewPassword     string `json:"newPassword"`
	}
	if err := c.ShouldBindJSON(&req); err != nil || req.CurrentPassword == "" || req.NewPassword == "" {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "currentPassword and newPassword required"})
		return
	}
	err := p.ChangePassword(userID, req.CurrentPassword, req.NewPassword)
	switch {
	case err == nil:
	case errors.Is(err, vault.ErrWrongCurrent):
		WriteAuditLog(h.db, username, "vault.change_password", "vault", gin.H{"result": "wrong current password"})
		c.JSON(vaultErrStatus(err), gin.H{"success": false, "error": err.Error()})
		return
	case errors.Is(err, vault.ErrWeakMaster), errors.Is(err, vault.ErrNotConfigured):
		c.JSON(vaultErrStatus(err), gin.H{"success": false, "error": err.Error()})
		return
	default:
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to rekey vault"})
		return
	}
	WriteAuditLog(h.db, username, "vault.change_password", "vault", nil)
	c.JSON(http.StatusOK, gin.H{"success": true})
}

// HandleUnlock POST /api/remote/vault/unlock {masterPassword}
// @Summary      Unlock the vault
// @Description  Verifies the master password and enters the unlocked state (auto-locks when idle); consecutive failures are audited
// @Tags         remote
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  object{masterPassword=string}  true  "Master password"
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Failure      409  {object}  ErrorResponse
// @Router       /remote/vault/unlock [post]
func (h *VaultHandler) HandleUnlock(c *gin.Context) {
	p, userID, username, ok := h.vaultDeps(c)
	if !ok {
		return
	}
	var req struct {
		MasterPassword string `json:"masterPassword"`
	}
	if err := c.ShouldBindJSON(&req); err != nil || req.MasterPassword == "" {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "masterPassword required"})
		return
	}
	until, err := p.Unlock(userID, req.MasterPassword)
	switch {
	case err == nil:
	case errors.Is(err, vault.ErrNotConfigured):
		c.JSON(vaultErrStatus(err), gin.H{"success": false, "error": err.Error()})
		return
	case errors.Is(err, vault.ErrWrongMaster):
		WriteAuditLog(h.db, username, "vault.unlock", "vault", gin.H{"result": "failed"})
		c.JSON(vaultErrStatus(err), gin.H{"success": false, "error": err.Error()})
		return
	default:
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to unlock"})
		return
	}
	WriteAuditLog(h.db, username, "vault.unlock", "vault", gin.H{"result": "ok"})
	c.JSON(http.StatusOK, gin.H{"success": true, "data": gin.H{
		"unlockedUntil": until.UTC().Format(time.RFC3339),
	}})
}

// HandleLock POST /api/remote/vault/lock
// @Summary      Lock the vault
// @Description  Immediately discards the in-memory unlock session (idempotent); later lookups/management require unlocking again
// @Tags         remote
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{}
// @Router       /remote/vault/lock [post]
func (h *VaultHandler) HandleLock(c *gin.Context) {
	p, userID, username, ok := h.vaultDeps(c)
	if !ok {
		return
	}
	p.Lock(userID)
	WriteAuditLog(h.db, username, "vault.lock", "vault", nil)
	c.JSON(http.StatusOK, gin.H{"success": true})
}

// ---------- Credential entries ----------

// HandleList GET /api/remote/vault/credentials
// @Summary      List vault credentials (metadata only)
// @Description  Contains only metadata such as label/target/username and a "has password" flag; neither ciphertext nor plaintext ever leaves
// @Tags         remote
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{}
// @Router       /remote/vault/credentials [get]
func (h *VaultHandler) HandleList(c *gin.Context) {
	p, userID, _, ok := h.vaultDeps(c)
	if !ok {
		return
	}
	metas, err := p.List(userID)
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to list credentials"})
		return
	}
	c.JSON(http.StatusOK, gin.H{"success": true, "data": metas})
}

// HandleUpsert PUT /api/remote/vault/credentials (requires unlock)
// Empty secret fields + existing entry = only change label/username metadata (the
// "label-only edit" path); a new entry must supply at least one secret field.
// Protocol allow-listing and port normalization happen in this layer (the guacd-facing
// surface); the normalized (agent, protocol, port) is passed to the provider.
// @Summary      Save or update a credential
// @Description  At most one entry per (agent, protocol, port); saving again counts as an update; the vault must be unlocked first
// @Tags         remote
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  object  true  "Credential (empty password/privateKey means keep the old value)"
// @Success      200  {object}  map[string]interface{}
// @Failure      423  {object}  ErrorResponse
// @Router       /remote/vault/credentials [put]
func (h *VaultHandler) HandleUpsert(c *gin.Context) {
	p, userID, username, ok := h.vaultDeps(c)
	if !ok {
		return
	}
	var req struct {
		AgentID    string `json:"agentId"`
		Protocol   string `json:"protocol"`
		Port       int    `json:"port"`
		Label      string `json:"label"`
		Username   string `json:"username"`
		Domain     string `json:"domain"`
		Password   string `json:"password"`
		PrivateKey string `json:"privateKey"`
	}
	if err := c.ShouldBindJSON(&req); err != nil ||
		strings.TrimSpace(req.AgentID) == "" || !guacSupportedProtocol(strings.ToLower(strings.TrimSpace(req.Protocol))) {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "agentId and protocol (rdp/vnc/ssh) required"})
		return
	}
	req.Protocol = strings.ToLower(strings.TrimSpace(req.Protocol))
	if req.Port <= 0 {
		req.Port = guacProtocolPort(req.Protocol)
	}
	req.AgentID = strings.TrimSpace(req.AgentID)

	meta, updated, err := p.Upsert(userID, vault.Entry{
		AgentID: req.AgentID, Protocol: req.Protocol, Port: req.Port,
		Label: strings.TrimSpace(req.Label), Username: req.Username, Domain: req.Domain,
		Password: req.Password, PrivateKey: req.PrivateKey,
	})
	switch {
	case err == nil:
	case errors.Is(err, vault.ErrLocked), errors.Is(err, vault.ErrNeedSecret):
		c.JSON(vaultErrStatus(err), gin.H{"success": false, "error": err.Error()})
		return
	default:
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to save credential"})
		return
	}
	WriteAuditLog(h.db, username, "vault.save", req.AgentID, gin.H{
		"protocol": req.Protocol, "port": req.Port, "label": meta.Label, "updated": updated,
	})
	c.JSON(http.StatusOK, gin.H{"success": true, "data": meta})
}

// HandleDelete DELETE /api/remote/vault/credentials/:id (requires unlock)
// @Summary      Delete a credential
// @Tags         remote
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{}
// @Failure      423  {object}  ErrorResponse
// @Router       /remote/vault/credentials/{id} [delete]
func (h *VaultHandler) HandleDelete(c *gin.Context) {
	p, userID, username, ok := h.vaultDeps(c)
	if !ok {
		return
	}
	id, err := strconv.ParseUint(c.Param("id"), 10, 64)
	if err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid credential id"})
		return
	}
	err = p.Delete(userID, uint(id))
	switch {
	case err == nil:
	case errors.Is(err, vault.ErrLocked), errors.Is(err, vault.ErrNotFound):
		c.JSON(vaultErrStatus(err), gin.H{"success": false, "error": err.Error()})
		return
	default:
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to delete credential"})
		return
	}
	WriteAuditLog(h.db, username, "vault.delete", c.Param("id"), nil)
	c.JSON(http.StatusOK, gin.H{"success": true})
}

// HandleExport GET /api/remote/vault/export?confirm=true (requires unlock + explicit confirmation)
// Exports a master-password-encrypted ciphertext bundle that can be restored with the
// master password in the future — plaintext is never exported (privacy default:
// credentials stay on this machine and export requires explicit intent). The bundle
// format is provider-defined (local uses wingman-vault-v1).
// @Summary      Export the vault (ciphertext bundle)
// @Description  Requires unlock and explicit confirm=true; contents are master-password-encrypted ciphertext with no plaintext credentials
// @Tags         remote
// @Produce      json
// @Security     BearerAuth
// @Param        confirm  query  bool  true  "Explicit confirmation of export"
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Failure      423  {object}  ErrorResponse
// @Router       /remote/vault/export [get]
func (h *VaultHandler) HandleExport(c *gin.Context) {
	p, userID, username, ok := h.vaultDeps(c)
	if !ok {
		return
	}
	if c.Query("confirm") != "true" {
		c.JSON(http.StatusBadRequest, gin.H{"success": false,
			"error": "export requires explicit confirm=true (credentials never leave in plaintext)"})
		return
	}
	bundle, err := p.Export(userID)
	switch {
	case err == nil:
	case errors.Is(err, vault.ErrLocked), errors.Is(err, vault.ErrNotConfigured):
		c.JSON(vaultErrStatus(err), gin.H{"success": false, "error": err.Error()})
		return
	default:
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to export"})
		return
	}
	WriteAuditLog(h.db, username, "vault.export", "vault", gin.H{"entries": vaultExportEntryCount(bundle)})
	c.JSON(http.StatusOK, gin.H{"success": true, "data": bundle})
}

// vaultExportEntryCount counts entries for auditing (the bundle format is
// provider-defined; counted by slice length, 0 if the shape does not match).
func vaultExportEntryCount(bundle map[string]any) int {
	if rv := reflect.ValueOf(bundle["credentials"]); rv.Kind() == reflect.Slice || rv.Kind() == reflect.Array {
		return rv.Len()
	}
	return 0
}

// ---------- Connection shortcut (injected into guacamole.go ticket issuance) ----------

// vaultLookupError is a lookup-semantic error: the message stays at ticket-surface
// wording while the provider sentinel is preserved in the chain (Unwrap) for
// VaultErrStatus/VaultErrMsg's errors.Is mapping.
type vaultLookupError struct {
	msg   string
	cause error
}

func (e *vaultLookupError) Error() string { return e.msg }
func (e *vaultLookupError) Unwrap() error { return e.cause }

var (
	errVaultLookupLocked  = &vaultLookupError{"vault locked: unlock before using saved credentials", vault.ErrLocked}
	errVaultLookupNoSaved = &vaultLookupError{"no saved credential for this target", vault.ErrNotFound}
	errVaultLookupDecrypt = &vaultLookupError{"failed to decrypt saved credential", vault.ErrDecrypt}
)

// VaultLookupSaved fetches and decrypts saved credentials for a target (requires
// unlock). Used by ticket issuance's useSaved injection; through the currently active
// provider, errors are normalized to lookup-semantic messages that can be mapped to
// API responses via VaultErrStatus/VaultErrMsg.
func VaultLookupSaved(userID uint, agentID, protocol string, port int) (username, password, domain string, err error) {
	p := vault.Active()
	if p == nil {
		return "", "", "", errors.New("vault provider not configured")
	}
	username, password, domain, err = p.Lookup(userID, agentID, protocol, port)
	if err == nil {
		return username, password, domain, nil
	}
	switch {
	case errors.Is(err, vault.ErrLocked):
		return "", "", "", errVaultLookupLocked
	case errors.Is(err, vault.ErrNotFound):
		return "", "", "", errVaultLookupNoSaved
	case errors.Is(err, vault.ErrDecrypt):
		return "", "", "", errVaultLookupDecrypt
	default:
		return "", "", "", err
	}
}

// vaultErrStatus maps provider sentinel errors → HTTP status codes (non-vault
// semantic errors map to 500; each handler supplies operation-specific messages).
func vaultErrStatus(err error) int {
	switch {
	case errors.Is(err, vault.ErrLocked):
		return http.StatusLocked
	case errors.Is(err, vault.ErrNotFound):
		return http.StatusNotFound
	case errors.Is(err, vault.ErrWrongMaster), errors.Is(err, vault.ErrWrongCurrent):
		return http.StatusUnauthorized
	case errors.Is(err, vault.ErrAlreadyConfigured), errors.Is(err, vault.ErrNotConfigured):
		return http.StatusConflict
	case errors.Is(err, vault.ErrWeakMaster), errors.Is(err, vault.ErrNeedSecret):
		return http.StatusBadRequest
	default:
		return http.StatusInternalServerError
	}
}

// VaultErrStatus maps vault errors → HTTP status codes (used by the guacamole ticket path)
func VaultErrStatus(err error) int {
	return vaultErrStatus(err)
}

// VaultErrMsg maps a vault error → API message text
func VaultErrMsg(err error) string {
	if err != nil {
		return err.Error()
	}
	return ""
}
