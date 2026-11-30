package handlers

// VaultProvider switch acceptance (root todo.md acceptance item 1: swapping the
// implementation is config-only, with no business code changed; the original
// semantics are taken over by the new implementation). The stub's semantics are
// deliberately unlike local's (unlock always succeeds, status always unlocked,
// lookup returns fixed credentials): the same handlers and the same caller
// follow the active provider across the switch, which is the measured proof
// that switching works with zero business-layer changes.

import (
	"net/http"
	"testing"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/vault"
)

const stubName = "test-stub"

// stubProvider in-memory fake implementation (no persistence, no encryption).
type stubProvider struct{}

func (stubProvider) Name() string { return stubName }
func (stubProvider) Status(uint) (vault.MasterStatus, error) {
	return vault.MasterStatus{Configured: true, Unlocked: true, UnlockedUntil: "2099-01-01T00:00:00Z", AutoLockAfterS: 60}, nil
}
func (stubProvider) Setup(uint, string) (time.Time, error) {
	return time.Now().Add(time.Minute), nil
}
func (stubProvider) Unlock(uint, string) (time.Time, error) {
	return time.Now().Add(time.Minute), nil
}
func (stubProvider) ChangePassword(uint, string, string) error { return nil }
func (stubProvider) Lock(uint) bool                            { return true }
func (stubProvider) List(uint) ([]vault.EntryMeta, error)      { return []vault.EntryMeta{}, nil }
func (stubProvider) Upsert(uint, vault.Entry) (vault.EntryMeta, bool, error) {
	return vault.EntryMeta{AgentID: "stub-entry"}, true, nil
}
func (stubProvider) Delete(uint, uint) error { return nil }
func (stubProvider) Export(uint) (map[string]any, error) {
	return map[string]any{"format": "stub-v1", "credentials": []any{}}, nil
}
func (stubProvider) Lookup(uint, string, string, int) (string, string, string, error) {
	return "stub-user", "stub-pass", "", nil
}

func TestVaultProviderSwitchByConfig(t *testing.T) {
	db := newDB(t)
	vault.Register(stubName, func(vault.Options) (vault.Provider, error) { return stubProvider{}, nil })
	vaultActivate(t, db, nil)
	h := NewVaultHandler(db)
	const uid = uint(109)

	// local semantics baseline: unlock returns 409 while unconfigured
	if code, _ := vaultDo(t, h, uid, "POST", "/unlock", `{"masterPassword":"whatever1"}`); code != http.StatusConflict {
		t.Fatalf("local unlock before setup should 409, got %d", code)
	}

	// Switching = re-activating (driven by WINGMAN_VAULT_PROVIDER in production) with zero business-code changes:
	// the stub semantics immediately take over the same set of endpoints
	if err := vault.Activate(stubName, vault.Options{}); err != nil {
		t.Fatalf("activate stub: %v", err)
	}
	if name := vault.ActiveName(); name != stubName {
		t.Fatalf("active should be %q, got %q", stubName, name)
	}
	if code, resp := vaultDo(t, h, uid, "GET", "/status", ""); code != 200 ||
		resp["data"].(map[string]any)["unlocked"] != true {
		t.Fatalf("stub status should be unlocked: %d %v", code, resp)
	}
	if code, _ := vaultDo(t, h, uid, "POST", "/unlock", `{"masterPassword":"whatever1"}`); code != 200 {
		t.Fatalf("stub unlock should accept any password, got %d", code)
	}

	// Adapter-layer duties do not follow the provider: shape validation stays in this layer (bad protocol 400), auditing still happens
	if code, _ := vaultDo(t, h, uid, "PUT", "/credentials",
		`{"agentId":"a1","protocol":"ftp","password":"x"}`); code != http.StatusBadRequest {
		t.Fatalf("handler-side validation must survive switch, got %d", code)
	}

	// Ticket lookup also goes through the active provider: the same caller receives the stub credentials
	user, pass, _, err := VaultLookupSaved(uid, "ag1", "ssh", 22)
	if err != nil || user != "stub-user" || pass != "stub-pass" {
		t.Fatalf("stub lookup: %q %q %v", user, pass, err)
	}

	// Switch back to local: semantics restored (the stub persists nothing, so from local's view it is unconfigured again)
	vaultActivate(t, db, nil)
	if code, resp := vaultDo(t, h, uid, "GET", "/status", ""); code != 200 ||
		resp["data"].(map[string]any)["configured"] != false {
		t.Fatalf("back to local should be unconfigured: %d %v", code, resp)
	}
	if code, _ := vaultDo(t, h, uid, "POST", "/unlock", `{"masterPassword":"whatever1"}`); code != http.StatusConflict {
		t.Fatalf("local semantics restored should 409, got %d", code)
	}
}

func TestVaultProviderNotConfiguredReports500(t *testing.T) {
	// No provider wired (fallback semantics for missing startup wiring): report unconfigured explicitly instead of silently falling back
	h := &VaultHandler{db: newDB(t), pick: func() vault.Provider { return nil }}

	code, resp := vaultDo(t, h, 110, "GET", "/status", "")
	if code != http.StatusInternalServerError || resp["error"] != "vault provider not configured" {
		t.Fatalf("unconfigured provider should 500: %d %v", code, resp)
	}
}
