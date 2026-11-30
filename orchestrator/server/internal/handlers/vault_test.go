package handlers

// Secret vault handler tests: lifecycle (setup/unlock/lock/status), entry
// management (metadata list carries no ciphertext, blank keeps old values,
// idempotent delete), export requires explicit confirmation, and ticket
// useSaved injection. Unlock sessions are contained in the provider instance:
// each test activates a per-test local implementation via vaultActivate
// (re-activation locks everything), so tests do not pollute each other.

import (
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/remoteticket"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/vault"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// vaultJSONCtx builds a test context carrying a logged-in identity and a JSON body.
func vaultJSONCtx(t *testing.T, userID uint, method, body string) (*gin.Context, *httptest.ResponseRecorder) {
	t.Helper()
	gin.SetMode(gin.TestMode)
	w := httptest.NewRecorder()
	c, _ := gin.CreateTestContext(w)
	c.Set("user_id", userID)
	c.Set("username", "tester")
	c.Set("role", "admin")
	var req *http.Request
	if body != "" {
		req = httptest.NewRequest(method, "/api/remote/vault", strings.NewReader(body))
		req.Header.Set("Content-Type", "application/json")
	} else {
		req = httptest.NewRequest(method, "/api/remote/vault", nil)
	}
	c.Request = req
	return c, w
}

// vaultDo convenience chain: handler invocation + status assertion + JSON decode.
func vaultDo(t *testing.T, h *VaultHandler, userID uint, method, path, body string) (int, map[string]any) {
	t.Helper()
	dispatch := map[string]func(*gin.Context){
		"GET /status":           h.HandleStatus,
		"POST /setup":           h.HandleSetup,
		"POST /change-password": h.HandleChangePassword,
		"POST /unlock":          h.HandleUnlock,
		"POST /lock":            h.HandleLock,
		"GET /credentials":      h.HandleList,
		"PUT /credentials":      h.HandleUpsert,
		"GET /export":           h.HandleExport,
	}[method+" "+path]
	if dispatch == nil {
		t.Fatalf("no handler for %s %s", method, path)
	}
	if method == http.MethodGet && path == "/export" {
		// export reads the query string, so build with a query attached
		c, w := vaultJSONCtx(t, userID, http.MethodGet, "")
		c.Request.URL.RawQuery = body // body is reused as the query string
		dispatch(c)
		return vaultDecode(t, w)
	}
	c, w := vaultJSONCtx(t, userID, method, body)
	dispatch(c)
	return vaultDecode(t, w)
}

func vaultDecode(t *testing.T, w *httptest.ResponseRecorder) (int, map[string]any) {
	t.Helper()
	var m map[string]any
	if err := json.Unmarshal(w.Body.Bytes(), &m); err != nil {
		t.Fatalf("decode response %q: %v", w.Body.String(), err)
	}
	return w.Code, m
}

func vaultDeleteDo(t *testing.T, h *VaultHandler, userID uint, id string) (int, map[string]any) {
	t.Helper()
	c, w := vaultJSONCtx(t, userID, http.MethodDelete, "")
	c.Params = gin.Params{{Key: "id", Value: id}}
	h.HandleDelete(c)
	return vaultDecode(t, w)
}

// vaultSetup creates a configured and unlocked vault (setup implies unlock).
func vaultSetup(t *testing.T, h *VaultHandler, userID uint, master string) {
	t.Helper()
	code, resp := vaultDo(t, h, userID, "POST", "/setup",
		fmt.Sprintf(`{"masterPassword":%q}`, master))
	if code != http.StatusOK {
		t.Fatalf("setup: %d %v", code, resp)
	}
}

// vaultActivate activates a per-test local implementation for a single test
// (session state lives inside the provider instance; re-activation locks
// everything). cfg is the provider config section (e.g. a SESSION_TTL override).
func vaultActivate(t *testing.T, db *gorm.DB, cfg map[string]string) {
	t.Helper()
	if err := vault.Activate(vault.LocalName, vault.Options{DB: db, Config: cfg}); err != nil {
		t.Fatalf("activate local vault: %v", err)
	}
}

// ---------- Master password lifecycle ----------

func TestVaultSetupUnlockLockLifecycle(t *testing.T) {
	db := newDB(t)
	vaultActivate(t, db, nil)
	h := NewVaultHandler(db)
	const uid = uint(101)

	// Unconfigured: status reports unconfigured; unlock returns 409
	code, resp := vaultDo(t, h, uid, "GET", "/status", "")
	if code != 200 || resp["data"].(map[string]any)["configured"] != false {
		t.Fatalf("initial status: %d %v", code, resp)
	}
	if code, resp = vaultDo(t, h, uid, "POST", "/unlock", `{"masterPassword":"whatever1"}`); code != http.StatusConflict {
		t.Fatalf("unlock before setup: %d %v", code, resp)
	}

	// Weak passwords are rejected
	if code, _ = vaultDo(t, h, uid, "POST", "/setup", `{"masterPassword":"short"}`); code != http.StatusBadRequest {
		t.Fatalf("short master should 400, got %d", code)
	}

	// A successful setup implies unlocked
	vaultSetup(t, h, uid, "master-pass-1")
	code, resp = vaultDo(t, h, uid, "GET", "/status", "")
	data := resp["data"].(map[string]any)
	if code != 200 || data["configured"] != true || data["unlocked"] != true {
		t.Fatalf("post-setup status: %d %v", code, resp)
	}
	if data["unlockedUntil"] == "" || data["unlockedUntil"] == nil {
		t.Fatalf("unlockedUntil should be present: %v", data)
	}

	// A second setup returns 409
	if code, _ = vaultDo(t, h, uid, "POST", "/setup", `{"masterPassword":"master-pass-2"}`); code != http.StatusConflict {
		t.Fatalf("second setup should 409, got %d", code)
	}

	// lock -> locked; wrong password 401; correct password unlocks
	vaultDo(t, h, uid, "POST", "/lock", "")
	if code, resp = vaultDo(t, h, uid, "GET", "/status", ""); resp["data"].(map[string]any)["unlocked"] != false {
		t.Fatalf("locked status: %d %v", code, resp)
	}
	if code, _ = vaultDo(t, h, uid, "POST", "/unlock", `{"masterPassword":"master-pass-2"}`); code != http.StatusUnauthorized {
		t.Fatalf("wrong password should 401, got %d", code)
	}
	if code, _ = vaultDo(t, h, uid, "POST", "/unlock", `{"masterPassword":"master-pass-1"}`); code != 200 {
		t.Fatalf("correct unlock: %d", code)
	}
	if code, resp = vaultDo(t, h, uid, "GET", "/status", ""); resp["data"].(map[string]any)["unlocked"] != true {
		t.Fatalf("re-unlocked status: %d %v", code, resp)
	}
}

func TestVaultUnlockTTLExpiryAutoLocks(t *testing.T) {
	db := newDB(t)
	// Short idle TTL: also covers the full config section -> provider -> status chain
	// (use a whole-second config value so autoLockAfterS is a meaningful non-zero assertion)
	vaultActivate(t, db, map[string]string{"SESSION_TTL": "2s"})
	h := NewVaultHandler(db)
	const uid = uint(102)
	if code, _ := vaultDo(t, h, uid, "POST", "/setup", `{"masterPassword":"master-pass-1"}`); code != http.StatusOK {
		t.Fatalf("setup: %d", code)
	}
	// The config section takes effect (independent of the unlock state, no timing dependency): the auto-lock duration reflects the config
	code, resp := vaultDo(t, h, uid, "GET", "/status", "")
	data := resp["data"].(map[string]any)
	if code != 200 || data["configured"] != true || data["autoLockAfterS"] != float64(2) {
		t.Fatalf("status should reflect SESSION_TTL: %d %v", code, data)
	}
	time.Sleep(2500 * time.Millisecond) // ample TTL margin; expiry check is monotonic-safe
	code, resp = vaultDo(t, h, uid, "GET", "/status", "")
	data = resp["data"].(map[string]any)
	if code != 200 || data["unlocked"] != false || data["unlockedUntil"] != nil {
		t.Fatalf("expired session should auto-lock: %d %v", code, data)
	}
	// Lazy cleanup already dropped the session: the lookup path returns 423 immediately (same path as the ticket-injection data source)
	if _, _, _, err := VaultLookupSaved(uid, "ag1", "ssh", 22); VaultErrStatus(err) != http.StatusLocked {
		t.Fatalf("lookup after expiry must be locked: %v", err)
	}
}

// ---------- Entry management ----------

func TestVaultUpsertListDeleteFlow(t *testing.T) {
	db := newDB(t)
	vaultActivate(t, db, nil)
	h := NewVaultHandler(db)
	const uid = uint(103)

	// While locked: PUT/DELETE always 423
	if code, _ := vaultDo(t, h, uid, "PUT", "/credentials",
		`{"agentId":"ag1","protocol":"ssh","password":"pw"}`); code != http.StatusLocked {
		t.Fatalf("upsert while locked should 423, got %d", code)
	}
	vaultSetup(t, h, uid, "master-pass-1")

	// A new entry must carry a secret field
	if code, _ := vaultDo(t, h, uid, "PUT", "/credentials",
		`{"agentId":"ag1","protocol":"ssh","username":"bob"}`); code != http.StatusBadRequest {
		t.Fatalf("new entry without secret should 400, got %d", code)
	}
	// Protocol allowlist
	if code, _ := vaultDo(t, h, uid, "PUT", "/credentials",
		`{"agentId":"ag1","protocol":"ftp","password":"pw"}`); code != http.StatusBadRequest {
		t.Fatalf("bad protocol should 400, got %d", code)
	}

	code, resp := vaultDo(t, h, uid, "PUT", "/credentials",
		`{"agentId":"ag1","protocol":"ssh","label":"工作机","username":"bob","password":"secret-pw"}`) // i18n-keep
	if code != 200 {
		t.Fatalf("save: %d %v", code, resp)
	}
	entry := resp["data"].(map[string]any)
	if entry["label"] != "工作机" || entry["hasPassword"] != true || entry["port"] != float64(22) { // i18n-keep
		t.Fatalf("saved entry meta: %v", entry)
	}

	// List: metadata visible, neither ciphertext nor plaintext password appears
	c, w := vaultJSONCtx(t, uid, http.MethodGet, "")
	h.HandleList(c)
	body := w.Body.String()
	if strings.Contains(body, "secret-pw") || strings.Contains(body, "passwordEnc") {
		t.Fatalf("list leaked secret: %s", body)
	}
	code, resp = vaultDecode(t, w)
	list := resp["data"].([]any)
	if code != 200 || len(list) != 1 {
		t.Fatalf("list: %d %v", code, resp)
	}
	got := list[0].(map[string]any)
	if got["agentId"] != "ag1" || got["username"] != "bob" || got["hasPassword"] != true {
		t.Fatalf("list entry: %v", got)
	}
	credID := fmt.Sprintf("%.0f", got["id"])

	// Delete requires unlocked state + ownership check (someone else's ID returns 404)
	if code, _ := vaultDeleteDo(t, h, 999, credID); code != http.StatusLocked {
		t.Fatalf("delete while locked should 423, got %d", code)
	}
	if code, _ := vaultDeleteDo(t, h, uid, "999999"); code != http.StatusNotFound {
		t.Fatalf("unknown id should 404, got %d", code)
	}
	if code, _ := vaultDeleteDo(t, h, uid, credID); code != 200 {
		t.Fatalf("delete: %d", code)
	}
	_, resp = vaultDo(t, h, uid, "GET", "/credentials", "")
	if n := len(resp["data"].([]any)); n != 0 {
		t.Fatalf("list after delete should be empty, got %d", n)
	}
}

func TestVaultUpsertKeepsSecretsWhenOmitted(t *testing.T) {
	db := newDB(t)
	vaultActivate(t, db, nil)
	h := NewVaultHandler(db)
	const uid = uint(104)
	vaultSetup(t, h, uid, "master-pass-1")

	vaultDo(t, h, uid, "PUT", "/credentials",
		`{"agentId":"ag1","protocol":"rdp","port":3389,"label":"旧标签","username":"bob","password":"secret-pw"}`) // i18n-keep
	// Relabel (secret fields blank): metadata updates, ciphertext preserved
	code, resp := vaultDo(t, h, uid, "PUT", "/credentials",
		`{"agentId":"ag1","protocol":"rdp","port":3389,"label":"新标签","username":"bob"}`) // i18n-keep
	if code != 200 {
		t.Fatalf("relabel: %d %v", code, resp)
	}
	if entry := resp["data"].(map[string]any); entry["label"] != "新标签" || entry["hasPassword"] != true { // i18n-keep
		t.Fatalf("relabel entry: %v", entry)
	}
	// The ciphertext really survived (verified via the lookup path, not just the hasPassword bit)
	user, pass, _, err := VaultLookupSaved(uid, "ag1", "rdp", 3389)
	if err != nil || user != "bob" || pass != "secret-pw" {
		t.Fatalf("secret must survive relabel: %q %q %v", user, pass, err)
	}
}

// ---------- Lookup (data source for ticket injection) ----------

func TestVaultLookupSavedPortFallbackAndErrors(t *testing.T) {
	db := newDB(t)
	vaultActivate(t, db, nil)
	h := NewVaultHandler(db)
	const uid = uint(105)

	// Locked state: errVaultLocked
	if _, _, _, err := VaultLookupSaved(uid, "ag1", "ssh", 22); VaultErrStatus(err) != http.StatusLocked {
		t.Fatalf("locked lookup: %v", err)
	}
	vaultSetup(t, h, uid, "master-pass-1")
	vaultDo(t, h, uid, "PUT", "/credentials",
		`{"agentId":"ag1","protocol":"ssh","username":"bob","password":"secret-pw"}`)

	// Explicit 22 and the normalized default port hit the same entry; a non-default port falls back to the default entry
	for _, port := range []int{22, 2222} {
		user, pass, _, err := VaultLookupSaved(uid, "ag1", "ssh", port)
		if err != nil || user != "bob" || pass != "secret-pw" {
			t.Fatalf("lookup port %d: %q %q %v", port, user, pass, err)
		}
	}
	// No entry for a different protocol
	if _, _, _, err := VaultLookupSaved(uid, "ag1", "vnc", 5900); VaultErrStatus(err) != http.StatusNotFound {
		t.Fatalf("missing entry should 404, got %v", err)
	}
}

// ---------- Export ----------

func TestVaultExportRequiresConfirmAndNeverPlaintext(t *testing.T) {
	db := newDB(t)
	vaultActivate(t, db, nil)
	h := NewVaultHandler(db)
	const uid = uint(106)
	vaultSetup(t, h, uid, "master-pass-1")
	vaultDo(t, h, uid, "PUT", "/credentials",
		`{"agentId":"ag1","protocol":"ssh","username":"bob","password":"secret-pw"}`)
	vaultDo(t, h, uid, "POST", "/lock", "")

	// Missing confirm: 400 (privacy by default - export must be explicit)
	if code, _ := vaultDo(t, h, uid, "GET", "/export", ""); code != http.StatusBadRequest {
		t.Fatalf("export without confirm should 400, got %d", code)
	}
	// confirm while locked: 423
	if code, _ := vaultDo(t, h, uid, "GET", "/export", "confirm=true"); code != http.StatusLocked {
		t.Fatalf("export while locked should 423, got %d", code)
	}
	// Unlocked + confirm: ciphertext bundle, never plaintext
	vaultDo(t, h, uid, "POST", "/unlock", `{"masterPassword":"master-pass-1"}`)
	c, w := vaultJSONCtx(t, uid, http.MethodGet, "")
	c.Request.URL.RawQuery = "confirm=true"
	h.HandleExport(c)
	if w.Code != 200 {
		t.Fatalf("export: %d %s", w.Code, w.Body.String())
	}
	if strings.Contains(w.Body.String(), "secret-pw") {
		t.Fatalf("export leaked plaintext: %s", w.Body.String())
	}
	var bundle struct {
		Data struct {
			Format string `json:"format"`
			KDF    struct {
				Salt       string `json:"salt"`
				WrappedKey string `json:"wrapped_key"`
			} `json:"kdf"`
			Credentials []struct {
				PasswordEnc string `json:"passwordEnc"`
			} `json:"credentials"`
		} `json:"data"`
	}
	if err := json.Unmarshal(w.Body.Bytes(), &bundle); err != nil {
		t.Fatalf("decode bundle: %v", err)
	}
	if bundle.Data.Format != "wingman-vault-v1" || bundle.Data.KDF.WrappedKey == "" ||
		len(bundle.Data.Credentials) != 1 || bundle.Data.Credentials[0].PasswordEnc == "" {
		t.Fatalf("bundle shape: %+v", bundle.Data)
	}
}

// ---------- Master password change ----------

func TestVaultChangePasswordKeepsEntries(t *testing.T) {
	db := newDB(t)
	vaultActivate(t, db, nil)
	h := NewVaultHandler(db)
	const uid = uint(107)
	vaultSetup(t, h, uid, "master-pass-1")
	vaultDo(t, h, uid, "PUT", "/credentials",
		`{"agentId":"ag1","protocol":"ssh","username":"bob","password":"secret-pw"}`)

	// Wrong current password -> 401
	if code, _ := vaultDo(t, h, uid, "POST", "/change-password",
		`{"currentPassword":"wrong-pass-x","newPassword":"master-pass-2"}`); code != http.StatusUnauthorized {
		t.Fatalf("wrong current should 401, got %d", code)
	}
	if code, _ := vaultDo(t, h, uid, "POST", "/change-password",
		`{"currentPassword":"master-pass-1","newPassword":"master-pass-2"}`); code != 200 {
		t.Fatalf("change password: %d", code)
	}
	// After the change: the old password fails to unlock, the new one succeeds, stored entries still decrypt
	vaultDo(t, h, uid, "POST", "/lock", "")
	if code, _ := vaultDo(t, h, uid, "POST", "/unlock", `{"masterPassword":"master-pass-1"}`); code != http.StatusUnauthorized {
		t.Fatalf("old password should 401 after change, got %d", code)
	}
	if code, _ := vaultDo(t, h, uid, "POST", "/unlock", `{"masterPassword":"master-pass-2"}`); code != 200 {
		t.Fatalf("new password should unlock, got %d", code)
	}
	_, pass, _, err := VaultLookupSaved(uid, "ag1", "ssh", 22)
	if err != nil || pass != "secret-pw" {
		t.Fatalf("entries must survive rekey: %q %v", pass, err)
	}
}

// ---------- Ticket useSaved injection (guacamole.go <-> vault.go wiring) ----------

func TestGuacTicketUseSavedInjectsVaultCredential(t *testing.T) {
	db := newDB(t)
	vaultActivate(t, db, nil)
	registry, _ := newRegistry(t)
	registry.Register("ag1", "host1", "127.0.0.1", nil)

	tickets := remoteticket.NewManager()
	defer tickets.Stop()
	guac := NewGuacamoleHandler(db, registry, tickets, "127.0.0.1:4822", "", "", "")
	vh := NewVaultHandler(db)
	const uid = uint(108)

	// No saved credential + useSaved: 404
	vaultSetup(t, vh, uid, "master-pass-1")
	body := `{"agentId":"ag1","protocol":"ssh","readOnly":true,"useSaved":true}`
	c, w := vaultJSONCtx(t, uid, http.MethodPost, body)
	guac.HandleTicketCreate(c)
	if w.Code != http.StatusNotFound {
		t.Fatalf("useSaved without entry should 404, got %d %s", w.Code, w.Body.String())
	}

	// Save one entry (matching agent/protocol; the port goes through default normalization)
	vaultDo(t, vh, uid, "PUT", "/credentials",
		`{"agentId":"ag1","protocol":"ssh","username":"bob","password":"secret-pw"}`)

	c, w = vaultJSONCtx(t, uid, http.MethodPost, body)
	guac.HandleTicketCreate(c)
	if w.Code != http.StatusOK {
		t.Fatalf("ticket with useSaved: %d %s", w.Code, w.Body.String())
	}
	var resp struct {
		Data struct {
			Ticket string `json:"ticket"`
		} `json:"data"`
	}
	if err := json.Unmarshal(w.Body.Bytes(), &resp); err != nil || resp.Data.Ticket == "" {
		t.Fatalf("ticket response: %s", w.Body.String())
	}
	tk, err := tickets.ValidateTicket(resp.Data.Ticket)
	if err != nil {
		t.Fatalf("validate ticket: %v", err)
	}
	if tk.Params["username"] != "bob" || tk.Params["password"] != "secret-pw" {
		t.Fatalf("vault injection missing: %v", tk.Params)
	}

	// Explicit request values win over saved ones (fill-missing semantics)
	c, w = vaultJSONCtx(t, uid, http.MethodPost,
		`{"agentId":"ag1","protocol":"ssh","readOnly":true,"useSaved":true,"username":"alice"}`)
	guac.HandleTicketCreate(c)
	if w.Code != http.StatusOK {
		t.Fatalf("explicit+saved ticket: %d %s", w.Code, w.Body.String())
	}
	var resp2 struct {
		Data struct {
			Ticket string `json:"ticket"`
		} `json:"data"`
	}
	_ = json.Unmarshal(w.Body.Bytes(), &resp2)
	tk2, _ := tickets.ValidateTicket(resp2.Data.Ticket)
	if tk2.Params["username"] != "alice" || tk2.Params["password"] != "secret-pw" {
		t.Fatalf("explicit must win username, saved fills password: %v", tk2.Params)
	}

	// The audit log records only the source enum, never credentials
	var logs []models.AuditLog
	db.Where("kind = ?", "desktop.ticket").Find(&logs)
	if len(logs) == 0 {
		t.Fatalf("ticket audit rows missing")
	}
	raw, _ := json.Marshal(logs)
	if strings.Contains(string(raw), "secret-pw") {
		t.Fatalf("audit leaked credential: %s", raw)
	}
}
