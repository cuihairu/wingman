package vault

import (
	"encoding/json"
	"errors"
	"strings"
	"testing"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
)

// LocalProvider full-lifecycle behavior surface: master password state machine
// (setup/unlock/change/lock), credential entry CRUD, export, and connection
// lookup. Sentinel errors are pinned one by one — the HTTP layer maps them to
// status codes, so any semantic drift turns the tests red.

func newLocalProv(t *testing.T) *LocalProvider {
	t.Helper()
	f, err := NewLocal(Options{DB: newTestDB(t)})
	if err != nil {
		t.Fatalf("new local: %v", err)
	}
	if f.Name() != LocalName {
		t.Fatalf("local provider name = %q, want %q", f.Name(), LocalName)
	}
	return f.(*LocalProvider)
}

func TestLocalMasterLifecycle(t *testing.T) {
	p := newLocalProv(t)
	const uid uint = 11
	const pass = "master-pass-1"

	// Pre-setup: Unlock / ChangePassword are both rejected as not-configured
	if _, err := p.Unlock(uid, pass); !errors.Is(err, ErrNotConfigured) {
		t.Fatalf("unlock before setup = %v, want ErrNotConfigured", err)
	}
	if err := p.ChangePassword(uid, pass, "new-pass-99"); !errors.Is(err, ErrNotConfigured) {
		t.Fatalf("change before setup = %v, want ErrNotConfigured", err)
	}

	// Weak passwords are blocked on both the setup and change paths
	if _, err := p.Setup(uid, "short"); !errors.Is(err, ErrWeakMaster) {
		t.Fatalf("weak setup = %v, want ErrWeakMaster", err)
	}
	until, err := p.Setup(uid, pass)
	if err != nil {
		t.Fatalf("setup: %v", err)
	}
	if !until.After(time.Now()) {
		t.Fatalf("setup should leave session unlocked until %v", until)
	}
	if _, err := p.Setup(uid, pass); !errors.Is(err, ErrAlreadyConfigured) {
		t.Fatalf("re-setup = %v, want ErrAlreadyConfigured", err)
	}

	st, err := p.Status(uid)
	if err != nil || !st.Configured || !st.Unlocked {
		t.Fatalf("after setup status should be configured+unlocked: %+v %v", st, err)
	}
	if _, err := time.Parse(time.RFC3339, st.UnlockedUntil); err != nil {
		t.Fatalf("unlockedUntil should be RFC3339: %q %v", st.UnlockedUntil, err)
	}

	// Wrong password on unlock vs wrong current password on change: each maps to its
	// own sentinel error (GCM auth failure folds into them)
	if _, err := p.Unlock(uid, "wrong-pass-x"); !errors.Is(err, ErrWrongMaster) {
		t.Fatalf("wrong unlock = %v, want ErrWrongMaster", err)
	}
	if err := p.ChangePassword(uid, "wrong-pass-x", "new-pass-99"); !errors.Is(err, ErrWrongCurrent) {
		t.Fatalf("wrong current = %v, want ErrWrongCurrent", err)
	}
	if err := p.ChangePassword(uid, pass, "short"); !errors.Is(err, ErrWeakMaster) {
		t.Fatalf("weak new = %v, want ErrWeakMaster", err)
	}

	// Successful change: the old password dies immediately, the new one unlocks
	if err := p.ChangePassword(uid, pass, "new-pass-99"); err != nil {
		t.Fatalf("change password: %v", err)
	}
	if _, err := p.Unlock(uid, pass); !errors.Is(err, ErrWrongMaster) {
		t.Fatalf("old pass after change = %v, want ErrWrongMaster", err)
	}
	if _, err := p.Unlock(uid, "new-pass-99"); err != nil {
		t.Fatalf("unlock with new pass: %v", err)
	}

	// Lock idempotence: first call on unlocked state returns true, next returns false
	if !p.Lock(uid) {
		t.Fatal("lock on unlocked should report was-unlocked")
	}
	if p.Lock(uid) {
		t.Fatal("second lock should report not-unlocked")
	}
	st, err = p.Status(uid)
	if err != nil || !st.Configured || st.Unlocked || st.UnlockedUntil != "" {
		t.Fatalf("locked status: %+v %v", st, err)
	}
}

func TestLocalChangePasswordKeepsCredentialsDecryptable(t *testing.T) {
	p := newLocalProv(t)
	const uid uint = 12
	if _, err := p.Setup(uid, "master-pass-1"); err != nil {
		t.Fatalf("setup: %v", err)
	}
	if _, _, err := p.Upsert(uid, Entry{AgentID: "a1", Protocol: "ssh", Port: 22, Password: "sekret-pass"}); err != nil {
		t.Fatalf("upsert: %v", err)
	}
	// Change only rewraps the DEK: stored ciphertext keeps working under the new password
	if err := p.ChangePassword(uid, "master-pass-1", "new-pass-99"); err != nil {
		t.Fatalf("change: %v", err)
	}
	p.Lock(uid)
	if _, _, err := p.Upsert(uid, Entry{AgentID: "a1", Protocol: "ssh", Port: 22}); !errors.Is(err, ErrLocked) {
		t.Fatalf("locked upsert = %v, want ErrLocked", err)
	}
	if err := p.Delete(uid, 1); !errors.Is(err, ErrLocked) {
		t.Fatalf("locked delete = %v, want ErrLocked", err)
	}
	if _, _, _, err := p.Lookup(uid, "a1", "ssh", 0); !errors.Is(err, ErrLocked) {
		t.Fatalf("locked lookup = %v, want ErrLocked", err)
	}
	if _, err := p.Unlock(uid, "new-pass-99"); err != nil {
		t.Fatalf("unlock with new pass: %v", err)
	}
	_, pw, _, err := p.Lookup(uid, "a1", "ssh", 0)
	if err != nil {
		t.Fatalf("lookup after change: %v", err)
	}
	if pw != "sekret-pass" {
		t.Fatalf("credential must stay decryptable across change, got %q", pw)
	}
}

func TestLocalUpsertSemantics(t *testing.T) {
	p := newLocalProv(t)
	const uid uint = 13
	if _, err := p.Setup(uid, "master-pass-1"); err != nil {
		t.Fatalf("setup: %v", err)
	}

	// A new entry without any secret field is rejected
	if _, _, err := p.Upsert(uid, Entry{AgentID: "a1", Protocol: "rdp", Port: 3389, Label: "L"}); !errors.Is(err, ErrNeedSecret) {
		t.Fatalf("new entry without secret = %v, want ErrNeedSecret", err)
	}

	meta, created, err := p.Upsert(uid, Entry{
		AgentID: "a1", Protocol: "rdp", Port: 3389,
		Label: "work rdp", Username: "admin", Domain: "CORP",
		Password: "pw-one",
	})
	if err != nil || !created {
		t.Fatalf("first upsert: created=%v err=%v", created, err)
	}
	if meta.ID == 0 || !meta.HasPassword || !meta.HasSecret || meta.Label != "work rdp" ||
		meta.Username != "admin" || meta.Domain != "CORP" {
		t.Fatalf("meta round-trip: %+v", meta)
	}

	// Storing the same tuple again = update; an empty secret keeps the old value
	// (the "rename the label without retyping the password" path)
	meta2, created2, err := p.Upsert(uid, Entry{
		AgentID: "a1", Protocol: "rdp", Port: 3389, Label: "renamed", Username: "admin2",
	})
	if err != nil || created2 {
		t.Fatalf("second upsert: created=%v err=%v", created2, err)
	}
	if meta2.ID != meta.ID || meta2.Label != "renamed" || !meta2.HasPassword {
		t.Fatalf("update should keep id and password: %+v", meta2)
	}
	if _, pw, _, err := p.Lookup(uid, "a1", "rdp", 3389); err != nil || pw != "pw-one" {
		t.Fatalf("empty-secret update must keep old password, got %q %v", pw, err)
	}

	// Explicitly providing a password = replace
	if _, _, err := p.Upsert(uid, Entry{AgentID: "a1", Protocol: "rdp", Port: 3389, Password: "pw-two"}); err != nil {
		t.Fatalf("replace password: %v", err)
	}
	if _, pw, _, err := p.Lookup(uid, "a1", "rdp", 3389); err != nil || pw != "pw-two" {
		t.Fatalf("explicit password must replace, got %q %v", pw, err)
	}

	// A new entry carrying only a private key: HasPassword false, HasSecret true,
	// password slot empty
	meta3, created3, err := p.Upsert(uid, Entry{AgentID: "a2", Protocol: "ssh", Port: 22, PrivateKey: "key-material"})
	if err != nil || !created3 || meta3.HasPassword || !meta3.HasSecret {
		t.Fatalf("key-only entry: created=%v meta=%+v err=%v", created3, meta3, err)
	}
	if _, pw, _, err := p.Lookup(uid, "a2", "ssh", 0); err != nil || pw != "" {
		t.Fatalf("key-only lookup should have empty password, got %q %v", pw, err)
	}

	list, err := p.List(uid)
	if err != nil || len(list) != 2 {
		t.Fatalf("list: n=%d err=%v", len(list), err)
	}
}

func TestLocalDeleteOwnershipAndMissing(t *testing.T) {
	p := newLocalProv(t)
	if _, err := p.Setup(21, "master-pass-1"); err != nil {
		t.Fatalf("setup: %v", err)
	}
	meta, _, err := p.Upsert(21, Entry{AgentID: "a1", Protocol: "ssh", Port: 22, Password: "pw"})
	if err != nil {
		t.Fatalf("upsert: %v", err)
	}

	if err := p.Delete(21, meta.ID+999); !errors.Is(err, ErrNotFound) {
		t.Fatalf("delete missing = %v, want ErrNotFound", err)
	}
	// An unconfigured user has no session at all -> ErrLocked; entries owned by
	// another user are treated as missing
	if _, err := p.Setup(22, "master-pass-1"); err != nil {
		t.Fatalf("setup user22: %v", err)
	}
	if _, _, err := p.Upsert(22, Entry{AgentID: "a2", Protocol: "vnc", Port: 5900, Password: "pw2"}); err != nil {
		t.Fatalf("upsert user22: %v", err)
	}
	if err := p.Delete(22, meta.ID); !errors.Is(err, ErrNotFound) {
		t.Fatalf("cross-user delete = %v, want ErrNotFound", err)
	}
	if err := p.Delete(21, meta.ID); err != nil {
		t.Fatalf("own delete: %v", err)
	}
	if list, err := p.List(21); err != nil || len(list) != 0 {
		t.Fatalf("list after delete: n=%d err=%v", len(list), err)
	}
}

func TestLocalExportShape(t *testing.T) {
	p := newLocalProv(t)
	const uid uint = 31
	const pass = "master-pass-1"

	// No session -> rejected as locked first; session without a master record
	// (white-box constructed) -> not configured
	if _, err := p.Export(uid); !errors.Is(err, ErrLocked) {
		t.Fatalf("locked export = %v, want ErrLocked", err)
	}
	p.storeSession(uid, []byte("not-a-real-dek"))
	if _, err := p.Export(uid); !errors.Is(err, ErrNotConfigured) {
		t.Fatalf("unconfigured export = %v, want ErrNotConfigured", err)
	}

	if _, err := p.Setup(uid, pass); err != nil {
		t.Fatalf("setup: %v", err)
	}
	if _, _, err := p.Upsert(uid, Entry{AgentID: "a1", Protocol: "ssh", Port: 22, Username: "root", Password: "sekret-pass"}); err != nil {
		t.Fatalf("upsert: %v", err)
	}
	blob, err := p.Export(uid)
	if err != nil {
		t.Fatalf("export: %v", err)
	}
	if blob["format"] != "wingman-vault-v1" {
		t.Fatalf("export format = %v", blob["format"])
	}
	kdf, ok := blob["kdf"].(map[string]any)
	if !ok || kdf["salt"] == "" || kdf["wrapped_key"] == "" {
		t.Fatalf("export kdf bundle: %+v", blob["kdf"])
	}
	creds, ok := blob["credentials"].([]exportEntry)
	if !ok || len(creds) != 1 || creds[0].Username != "root" || creds[0].PasswordEnc == "" {
		t.Fatalf("export credentials: %+v", blob["credentials"])
	}
	if _, err := time.Parse(time.RFC3339, blob["exportedAt"].(string)); err != nil {
		t.Fatalf("exportedAt should be RFC3339: %v", err)
	}
	// Privacy default: the serialized export bundle must not contain plaintext
	// (the password must not leak into errors either)
	raw, err := json.Marshal(blob)
	if err != nil {
		t.Fatalf("marshal export: %v", err)
	}
	if strings.Contains(string(raw), "sekret-pass") || strings.Contains(string(raw), pass) {
		t.Fatal("export must never contain plaintext secrets")
	}
}

func TestLocalLookupFallbackAndTamper(t *testing.T) {
	p := newLocalProv(t)
	const uid uint = 41
	if _, err := p.Setup(uid, "master-pass-1"); err != nil {
		t.Fatalf("setup: %v", err)
	}
	if _, _, err := p.Upsert(uid, Entry{AgentID: "a1", Protocol: "ssh", Port: 22, Username: "root", Password: "pw-ssh"}); err != nil {
		t.Fatalf("upsert: %v", err)
	}

	// port 0 normalizes to the protocol default; an explicit equal-valued port hits exactly
	if user, pw, _, err := p.Lookup(uid, "a1", "ssh", 0); err != nil || user != "root" || pw != "pw-ssh" {
		t.Fatalf("normalized lookup: %q %q %v", user, pw, err)
	}
	// No entry for the non-default port -> falls back to the default-port entry
	// (bridges stored/lookup form differences)
	if _, pw, _, err := p.Lookup(uid, "a1", "ssh", 2222); err != nil || pw != "pw-ssh" {
		t.Fatalf("fallback lookup: %q %v", pw, err)
	}
	if _, _, _, err := p.Lookup(uid, "a9", "ssh", 0); !errors.Is(err, ErrNotFound) {
		t.Fatalf("missing agent = %v, want ErrNotFound", err)
	}
	if _, _, _, err := p.Lookup(uid, "a1", "vnc", 0); !errors.Is(err, ErrNotFound) {
		t.Fatalf("missing protocol = %v, want ErrNotFound", err)
	}

	// Ciphertext tampered in the DB: GCM auth fails -> ErrDecrypt (wrong passwords
	// share this channel; a direct DB write here can only mean corruption)
	var cred models.RemoteCredential
	if err := p.db.Where("user_id = ?", uid).First(&cred).Error; err != nil {
		t.Fatalf("load cred: %v", err)
	}
	if err := p.db.Model(&cred).Update("password_enc", "deadbeef").Error; err != nil {
		t.Fatalf("tamper: %v", err)
	}
	if _, _, _, err := p.Lookup(uid, "a1", "ssh", 0); !errors.Is(err, ErrDecrypt) {
		t.Fatalf("tampered lookup = %v, want ErrDecrypt", err)
	}
}
