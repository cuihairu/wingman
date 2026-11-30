package handlers

// File operation audit report tests (design §15.1 second version): full-chain
// lifecycle of ticket→session snapshot (stored on WS connect / cleared on
// session close), report payload validation, where the view/control permission
// matrix lands on the audit channel (download needs view, upload inlines
// control), and the fallback row for unknown tickets.

import (
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"
	"unicode/utf8"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/rbac"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/remoteticket"
	"github.com/gin-gonic/gin"
	"github.com/gorilla/websocket"
	"gorm.io/gorm"
)

// asPermissions injects a test identity with the given permission codes
// (replicating middleware.PermissionRequired's c.Set("permissions", ...)
// contract; all three keys user_id/username/role must be present to pass
// middleware.GetCurrentUser's type assertions, which actorName relies on).
func asPermissions(codes ...string) gin.HandlerFunc {
	return func(c *gin.Context) {
		c.Set("user_id", uint(7))
		c.Set("username", "admin")
		c.Set("role", "admin")
		if len(codes) > 0 {
			c.Set("permissions", codes)
		}
		c.Next()
	}
}

// newFileOpsEnv builds the full-chain environment: mock guacd + gateway +
// ticket/WS routes, returning the gateway and DB for snapshot assertions.
// Each case registers its own report route with the permissions it needs
// (newFileOpsReportRouter).
func newFileOpsEnv(t *testing.T, guacdAddr string) (*guacMockEnv, *GuacamoleHandler, *gorm.DB) {
	t.Helper()
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	if err := rbac.Seed(db); err != nil {
		t.Fatalf("seed rbac: %v", err)
	}
	admin := models.User{Username: "admin", Password: "x", Role: "admin", Active: true}
	if err := db.Create(&admin).Error; err != nil {
		t.Fatalf("create admin: %v", err)
	}
	reg, _ := newRegistry(t)
	reg.Register("guac-agent", "guac-host", "127.0.0.1", nil)

	tickets := remoteticket.NewManager()
	t.Cleanup(tickets.Stop)
	h := NewGuacamoleHandler(db, reg, tickets, guacdAddr, "", "", "")

	r := gin.New()
	api := r.Group("/api", asAdmin(admin.ID))
	api.POST("/remote/tickets", h.HandleTicketCreate)
	r.GET("/api/remote/guacamole", h.HandleWS)
	srv := httptest.NewServer(r)
	t.Cleanup(srv.Close)

	return &guacMockEnv{srv: srv, agentID: "guac-agent"}, h, db
}

// newFileOpsReportRouter assembles the report route for the given permission codes.
func newFileOpsReportRouter(db *gorm.DB, h *GuacamoleHandler, perms []string) *gin.Engine {
	r := gin.New()
	r.POST("/api/remote/file-ops", asPermissions(perms...), NewRemoteFileOpsHandler(db, h).HandleReport)
	return r
}

// postFileOp sends one payload to the report route and returns the response.
func postFileOp(t *testing.T, r *gin.Engine, body string) *httptest.ResponseRecorder {
	t.Helper()
	w := httptest.NewRecorder()
	req := httptest.NewRequest(http.MethodPost, "/api/remote/file-ops", strings.NewReader(body))
	req.Header.Set("Content-Type", "application/json")
	r.ServeHTTP(w, req)
	return w
}

// auditFileOpRow fetches the audit row of the given kind (asserts exactly one row).
func auditFileOpRow(t *testing.T, db *gorm.DB, kind string) models.AuditLog {
	t.Helper()
	var rows []models.AuditLog
	if err := db.Where("kind = ?", kind).Find(&rows).Error; err != nil {
		t.Fatalf("query audit rows: %v", err)
	}
	if len(rows) != 1 {
		t.Fatalf("audit rows for %s: got %d want 1", kind, len(rows))
	}
	return rows[0]
}

// auditMeta parses an audit row's meta JSON.
func auditMeta(t *testing.T, row models.AuditLog) map[string]any {
	t.Helper()
	var meta map[string]any
	if err := json.Unmarshal([]byte(row.Meta), &meta); err != nil {
		t.Fatalf("decode audit meta %q: %v", row.Meta, err)
	}
	return meta
}

// fileOpsWaitFor polls for asynchronous session lifecycle events (storage/
// cleanup run in the read-pump goroutine). 10s cap: under heavy shared-machine
// load, goroutine scheduling can be markedly slower than usual.
func fileOpsWaitFor(t *testing.T, what string, cond func() bool) {
	t.Helper()
	deadline := time.Now().Add(10 * time.Second)
	for time.Now().Before(deadline) {
		if cond() {
			return
		}
		time.Sleep(20 * time.Millisecond)
	}
	t.Fatalf("condition not met in time: %s", what)
}

// TestFileOpSessionSnapshotLifecycle full chain: after WS connect the ticket
// resolves back to a session snapshot; once the session closes the snapshot is
// cleared (the report window matches the session lifecycle, leaving no
// reusable attribution key).
func TestFileOpSessionSnapshotLifecycle(t *testing.T) {
	m := startMockGuacd(t, guacRealSSHArgs)
	env, h, _ := newFileOpsEnv(t, m.ln.Addr().String())

	ticket := env.requestTicket(t, `{"agentId":"guac-agent","protocol":"ssh","username":"u","password":"p"}`)
	if _, ok := h.ResolveFileOpSession(ticket); ok {
		t.Fatalf("snapshot must not exist before WS connect (stored only after session established)")
	}

	// Cannot use dialAndWaitHandshake: it closes the WS in a defer, while the
	// snapshot's lifetime depends on the client staying connected — closing
	// too early lets the [Store, Delete] window slip past the polling
	dialer := websocket.Dialer{HandshakeTimeout: 5 * time.Second}
	wsURL := "ws" + strings.TrimPrefix(env.srv.URL, "http") + "/api/remote/guacamole?ticket=" + ticket
	conn, _, err := dialer.Dial(wsURL, nil)
	if err != nil {
		t.Fatalf("ws dial: %v", err)
	}
	_ = conn.SetReadDeadline(time.Now().Add(5 * time.Second))
	_, first, err := conn.ReadMessage()
	if err != nil {
		t.Fatalf("read uuid frame: %v", err)
	}
	if !strings.HasPrefix(string(first), "0.,") {
		t.Fatalf("first frame should be tunnel uuid, got %q", string(first))
	}

	// Snapshot storage happens after the desktop.connect audit — poll for the landing point instead of asserting immediately
	fileOpsWaitFor(t, "snapshot exists while session open", func() bool {
		_, ok := h.ResolveFileOpSession(ticket)
		return ok
	})
	snap, _ := h.ResolveFileOpSession(ticket)
	if snap.SessionID == "" || snap.AgentID != "guac-agent" || snap.Protocol != "ssh" || snap.Username != "admin" {
		t.Errorf("snapshot fields wrong: %+v", snap)
	}
	if snap.ReadOnly {
		t.Errorf("snapshot ReadOnly should follow ticket (absent=false), got true")
	}

	// Client disconnect → read pump exits → closeSession deletes the snapshot
	_ = conn.Close()
	fileOpsWaitFor(t, "snapshot cleanup after session close", func() bool {
		_, ok := h.ResolveFileOpSession(ticket)
		return !ok
	})
}

// TestFileOpsReportValidation payload validation: bad JSON, invalid action
// (including list, which is not audited), invalid result, empty/oversized
// path, negative sizeBytes, out-of-range attempts — all 400 and no audit row.
func TestFileOpsReportValidation(t *testing.T) {
	_, h, db := newFileOpsEnv(t, "127.0.0.1:1") // guacd unreachable: this group never uses WS
	r := newFileOpsReportRouter(db, h, []string{"desktop:view"})
	longPath := strings.Repeat("好", 4097) // i18n-keep

	for _, tc := range []struct{ name, body string }{
		{"broken json", `{`},
		{"empty action", `{"action":"","path":"/a","result":"ok"}`},
		{"list is not audited", `{"action":"list","path":"/a","result":"ok"}`},
		{"unknown action", `{"action":"rename","path":"/a","result":"ok"}`},
		{"bad result", `{"action":"download","path":"/a","result":"maybe"}`},
		{"empty path", `{"action":"download","path":"","result":"ok"}`},
		{"oversize path", fmt.Sprintf(`{"action":"download","path":%q,"result":"ok"}`, longPath)},
		{"negative size", `{"action":"download","path":"/a","result":"ok","sizeBytes":-1}`},
		{"attempts out of range", `{"action":"download","path":"/a","result":"ok","attempts":9}`},
	} {
		w := postFileOp(t, r, tc.body)
		if w.Code != http.StatusBadRequest {
			t.Errorf("%s: got %d want 400 (%s)", tc.name, w.Code, w.Body.String())
		}
	}
	var count int64
	db.Table("audit_logs").Count(&count)
	if count != 0 {
		t.Errorf("rejected reports must not be audited, got %d rows", count)
	}
}

// TestFileOpsDownloadReportHappyPathAudit: reporting a successful download
// with a view identity returns 200 plus an audit row; the meta session/agent/
// protocol come from the server-side snapshot, not the request body.
func TestFileOpsDownloadReportHappyPathAudit(t *testing.T) {
	_, h, db := newFileOpsEnv(t, "127.0.0.1:1")
	h.opSessions.Store("tk-snap", GuacFileOpSession{
		SessionID: "sess-1", AgentID: "agent-7", Protocol: "ssh", Username: "admin", ReadOnly: false,
	})
	r := newFileOpsReportRouter(db, h, []string{"desktop:view"})

	w := postFileOp(t, r, `{"ticket":"tk-snap","action":"download","path":"/var/log/app.log","result":"ok","sizeBytes":1234,"attempts":2}`)
	if w.Code != http.StatusOK {
		t.Fatalf("download report: got %d want 200 (%s)", w.Code, w.Body.String())
	}
	row := auditFileOpRow(t, db, "desktop.file_download")
	if row.Actor != "admin" || row.Target != "/var/log/app.log" {
		t.Errorf("actor/target wrong: %+v", row)
	}
	meta := auditMeta(t, row)
	if meta["session"] != "sess-1" || meta["agent"] != "agent-7" || meta["protocol"] != "ssh" {
		t.Errorf("meta must carry server-resolved session snapshot: %v", meta)
	}
	if meta["read_only"] != false || meta["result"] != "ok" || meta["attempts"] != float64(2) || meta["sizeBytes"] != float64(1234) {
		t.Errorf("meta extras wrong: %v", meta)
	}
}

// TestFileOpsUploadReportRequiresControl: where the permission matrix lands
// on the audit channel — upload reports require desktop:control (view-only
// identities get 403 and no audit row), download reports suffice with view.
func TestFileOpsUploadReportRequiresControl(t *testing.T) {
	_, h, db := newFileOpsEnv(t, "127.0.0.1:1")
	h.opSessions.Store("tk-snap", GuacFileOpSession{
		SessionID: "sess-1", AgentID: "agent-7", Protocol: "ssh", Username: "admin", ReadOnly: true,
	})
	viewRouter := newFileOpsReportRouter(db, h, []string{"desktop:view"})
	ctrlRouter := newFileOpsReportRouter(db, h, []string{"desktop:control"})
	body := `{"ticket":"tk-snap","action":"upload","path":"/tmp/a.bin","result":"ok","sizeBytes":9}`

	if w := postFileOp(t, viewRouter, body); w.Code != http.StatusForbidden {
		t.Errorf("view-only upload report: got %d want 403 (%s)", w.Code, w.Body.String())
	}
	var count int64
	db.Table("audit_logs").Count(&count)
	if count != 0 {
		t.Fatalf("rejected upload report must not be audited, got %d rows", count)
	}

	if w := postFileOp(t, ctrlRouter, body); w.Code != http.StatusOK {
		t.Fatalf("control upload report: got %d want 200 (%s)", w.Code, w.Body.String())
	}
	row := auditFileOpRow(t, db, "desktop.file_upload")
	meta := auditMeta(t, row)
	if meta["read_only"] != true {
		t.Errorf("meta read_only should follow snapshot: %v", meta)
	}
}

// TestFileOpsReportUnknownTicketFallsBackToNoSession: ticket resolution
// failure (process restart / session already closed) lands a no_session
// fallback row rather than a rejection — the report itself is still worth
// recording.
func TestFileOpsReportUnknownTicketFallsBackToNoSession(t *testing.T) {
	_, h, db := newFileOpsEnv(t, "127.0.0.1:1")
	r := newFileOpsReportRouter(db, h, nil) // no permissions injected: download does not rely on inline handler checks

	w := postFileOp(t, r, `{"ticket":"tk-gone","action":"download","path":"/a.log","result":"fail","error":"sftp gone"}`)
	if w.Code != http.StatusOK {
		t.Fatalf("fallback report: got %d want 200 (%s)", w.Code, w.Body.String())
	}
	meta := auditMeta(t, auditFileOpRow(t, db, "desktop.file_download"))
	if meta["no_session"] != true {
		t.Errorf("fallback row must be flagged no_session: %v", meta)
	}
	if _, has := meta["session"]; has {
		t.Errorf("fallback row must not carry session: %v", meta)
	}
	if meta["error"] != "sftp gone" {
		t.Errorf("client-reported error should be kept: %v", meta)
	}
}

// TestFileOpsReportErrorTextTruncated: oversized failure reasons are truncated before storage.
func TestFileOpsReportErrorTextTruncated(t *testing.T) {
	_, h, db := newFileOpsEnv(t, "127.0.0.1:1")
	r := newFileOpsReportRouter(db, h, []string{"desktop:view"})
	longErr := strings.Repeat("x", 600)

	w := postFileOp(t, r, fmt.Sprintf(`{"action":"download","path":"/a","result":"fail","error":%q}`, longErr))
	if w.Code != http.StatusOK {
		t.Fatalf("report: got %d want 200 (%s)", w.Code, w.Body.String())
	}
	meta := auditMeta(t, auditFileOpRow(t, db, "desktop.file_download"))
	stored, _ := meta["error"].(string)
	if utf8.RuneCountInString(stored) != 513 || !strings.HasSuffix(stored, "…") {
		t.Errorf("error should be truncated to 512 runes + ellipsis, got %d runes: %q", utf8.RuneCountInString(stored), stored)
	}
}

// TestCurrentActorHasPermission: wildcard and exact code matching; missing permissions or wrong types are rejected.
func TestCurrentActorHasPermission(t *testing.T) {
	build := func(perms any) *gin.Context {
		c, _ := gin.CreateTestContext(httptest.NewRecorder())
		if perms != nil {
			c.Set("permissions", perms)
		}
		return c
	}
	if !currentActorHasPermission(build([]string{"*"}), "desktop:control") {
		t.Errorf("admin wildcard must match any code")
	}
	if !currentActorHasPermission(build([]string{"desktop:view", "desktop:control"}), "desktop:control") {
		t.Errorf("exact code must match")
	}
	if currentActorHasPermission(build([]string{"desktop:view"}), "desktop:control") {
		t.Errorf("missing code must not match")
	}
	if currentActorHasPermission(build(nil), "desktop:control") {
		t.Errorf("absent permissions must not match")
	}
	if currentActorHasPermission(build("desktop:control"), "desktop:control") {
		t.Errorf("wrong type must not match")
	}
}
