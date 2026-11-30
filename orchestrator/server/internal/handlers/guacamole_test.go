package handlers

import (
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/remoteticket"
	"github.com/gin-gonic/gin"
)

// ---------- guacEncode ----------

func TestGuacEncode(t *testing.T) {
	cases := []struct {
		opcode string
		args   []string
		want   string
	}{
		{"size", []string{"1024", "768", "96"}, "4.size,4.1024,3.768,2.96;"},
		{"select", []string{"rdp"}, "6.select,3.rdp;"},
		{"connect", []string{"hostname", "3389"}, "7.connect,8.hostname,4.3389;"},
		{"", []string{"uuid-1"}, "0.,6.uuid-1;"},
		{"sync", nil, "4.sync;"},
	}
	for _, tc := range cases {
		if got := guacEncode(tc.opcode, tc.args...); got != tc.want {
			t.Errorf("guacEncode(%q, %v) = %q, want %q", tc.opcode, tc.args, got, tc.want)
		}
	}
}

// ---------- guacParseArgs: real guacd args response shapes ----------

func TestGuacParseArgs(t *testing.T) {
	// Real guacd 1.5.x response shape for select rdp: the first segment is the
	// protocol version name (VERSION_x_y_z), and connect must respond
	// positionally — the version segment cannot be skipped, otherwise all
	// arguments shift down by one and guacd rejects with "Client did not
	// return the expected number of arguments" (observed in e2e; regression
	// guard).
	rdp := "4.args,13.VERSION_1_5_0,8.hostname,4.port,6.domain,8.username,8.password," +
		"8.security,11.ignore-cert,11.color-depth,5.width,6.height,9.read-only;"
	got := guacParseArgs(rdp)
	want := []string{"VERSION_1_5_0", "hostname", "port", "domain", "username", "password",
		"security", "ignore-cert", "color-depth", "width", "height", "read-only"}
	if len(got) != len(want) {
		t.Fatalf("args count = %d, want %d: %v", len(got), len(want), got)
	}
	for i := range want {
		if got[i] != want[i] {
			t.Errorf("args[%d] = %q, want %q", i, got[i], want[i])
		}
	}

	if guacParseArgs("5.error,3.bad;") != nil {
		t.Errorf("non-args instruction should return nil")
	}
	if guacParseArgs("") != nil {
		t.Errorf("empty frame should return nil")
	}
}

// ---------- connect positional assembly (core of protocol correctness) ----------

func TestGuacConnectValuesAlignedToArgs(t *testing.T) {
	// guacd's args list includes the version segment and parameters not being
	// provided: the version slot is echoed back as placeholder, every other
	// unset slot must be an empty string, and the total count must match the
	// list length
	argNames := guacParseArgs("4.args,13.VERSION_1_5_0,8.hostname,4.port,8.username,8.password,6.domain,11.color-depth,9.read-only,5.width,6.height;")
	table := guacParamTable("rdp", "10.0.0.5", 3389,
		map[string]string{"username": "admin", "password": "secret"}, 1920, 1080, true)
	guacApplyVersionArg(argNames, table)
	values := buildConnectValues(argNames, table)
	want := []string{"VERSION_1_5_0", "10.0.0.5", "3389", "admin", "secret", "", "32", "true", "1920", "1080"}
	if len(values) != len(want) {
		t.Fatalf("values count = %d, want %d: %v", len(values), len(want), values)
	}
	for i := range want {
		if values[i] != want[i] {
			t.Errorf("values[%d] = %q, want %q", i, values[i], want[i])
		}
	}
	if len(values) != len(argNames) {
		t.Fatalf("connect values (%d) must align with args names (%d)", len(values), len(argNames))
	}

	// Visible format of the whole instruction: values carry no "name=" prefix (regression guard for the cockpit-variant defect)
	line := guacEncode("connect", values...)
	if strings.Contains(line, "hostname=") || strings.Contains(line, "password=") {
		t.Errorf("connect values must be bare values, not name=value: %s", line)
	}
}

func TestGuacApplyVersionArg(t *testing.T) {
	// Real guacd 1.5.5 ssh list (39 segments, leading version) → 39 connect values
	sshArgs := "4.args,13.VERSION_1_5_0,8.hostname,8.host-key,4.port,8.username,8.password," +
		"9.font-name,9.font-size,11.enable-sftp,19.sftp-root-directory,21.sftp-disable-download," +
		"19.sftp-disable-upload,11.private-key,10.passphrase,12.color-scheme,7.command," +
		"15.typescript-path,15.typescript-name,22.create-typescript-path,14.recording-path," +
		"14.recording-name,24.recording-exclude-output,23.recording-exclude-mouse," +
		"22.recording-include-keys,21.create-recording-path,9.read-only,21.server-alive-interval," +
		"9.backspace,13.terminal-type,10.scrollback,6.locale,8.timezone,12.disable-copy," +
		"13.disable-paste,15.wol-send-packet,12.wol-mac-addr,18.wol-broadcast-addr," +
		"12.wol-udp-port,13.wol-wait-time;"
	argNames := guacParseArgs(sshArgs)
	if len(argNames) != 39 {
		t.Fatalf("ssh args count = %d, want 39", len(argNames))
	}
	table := guacParamTable("ssh", "127.0.0.1", 2222,
		map[string]string{"username": "test", "password": "test"}, 1024, 768, false)
	guacApplyVersionArg(argNames, table)
	values := buildConnectValues(argNames, table)
	if len(values) != len(argNames) {
		t.Fatalf("values (%d) must align with args (%d)", len(values), len(argNames))
	}
	if values[0] != "VERSION_1_5_0" {
		t.Errorf("values[0] should echo version, got %q", values[0])
	}
	if values[1] != "127.0.0.1" || values[3] != "2222" || values[4] != "test" || values[5] != "test" {
		t.Errorf("positional values wrong: %v", values[:6])
	}
	// Empty list / list without version segment: no panic, no injection
	safe := map[string]string{}
	guacApplyVersionArg(nil, safe)
	if len(safe) != 0 {
		t.Errorf("nil names should not inject")
	}
	guacApplyVersionArg([]string{"hostname"}, safe)
	if len(safe) != 0 {
		t.Errorf("non-version first name should not inject")
	}
}

func TestGuacParamTablePerProtocol(t *testing.T) {
	rdp := guacParamTable("rdp", "h", 3389, nil, 0, 0, false)
	if rdp["security"] != "any" || rdp["ignore-cert"] != "true" || rdp["color-depth"] != "32" {
		t.Errorf("rdp defaults missing: %v", rdp)
	}
	// Audio must be explicitly disabled: the official guacd image lacks audio
	// encoders, and an RDP audio stream triggers a guac_audio_assign_encoder
	// NULL crash (observed in e2e)
	if rdp["disable-audio"] != "true" {
		t.Errorf("rdp must disable audio: %v", rdp)
	}
	if _, ok := rdp["width"]; ok {
		t.Errorf("width should be omitted when 0")
	}
	vnc := guacParamTable("vnc", "h", 5900, map[string]string{"password": "pw"}, 0, 0, true)
	if vnc["password"] != "pw" || vnc["read-only"] != "true" || vnc["color-depth"] != "32" {
		t.Errorf("vnc table wrong: %v", vnc)
	}
	ssh := guacParamTable("ssh", "h", 22, map[string]string{"username": "u", "password": "p"}, 0, 0, false)
	if ssh["username"] != "u" || ssh["password"] != "p" || ssh["read-only"] != "false" {
		t.Errorf("ssh table wrong: %v", ssh)
	}
	if _, ok := ssh["color-depth"]; ok {
		t.Errorf("ssh should not carry color-depth")
	}
}

// ---------- guacIsInternal (ping interception decision) ----------

func TestGuacIsInternal(t *testing.T) {
	cases := []struct {
		frame string
		want  bool
	}{
		{"0.,12.abc123def456;", true}, // empty opcode (uuid/ping family)
		{"0.5.ping;", true},           // INTERNAL_DATA ping (empty opcode, single element)
		{"4.size,3.256;", false},      // normal instruction
		{"6.select,3.rdp;", false},    // normal instruction
		{"size,3.256;", false},        // no length prefix
		{".ping;", false},             // empty length segment
		{"1a.size,3.256;", false},     // non-numeric length
	}
	for _, tc := range cases {
		if got := guacIsInternal([]byte(tc.frame)); got != tc.want {
			t.Errorf("guacIsInternal(%q) = %v, want %v", tc.frame, got, tc.want)
		}
	}
}

// ---------- Ticket dual-channel extraction ----------

func TestGuacTicketFromRequest(t *testing.T) {
	req := httptest.NewRequest(http.MethodGet, "/api/remote/guacamole?ticket=abc123", nil)
	if got := guacTicketFromRequest(req); got != "abc123" {
		t.Errorf("query channel: got %q", got)
	}

	req2 := httptest.NewRequest(http.MethodGet, "/api/remote/guacamole", nil)
	req2.Header.Set("Sec-WebSocket-Protocol", "ticket-via-subproto")
	if got := guacTicketFromRequest(req2); got != "ticket-via-subproto" {
		t.Errorf("subprotocol channel: got %q", got)
	}

	req3 := httptest.NewRequest(http.MethodGet, "/api/remote/guacamole", nil)
	if got := guacTicketFromRequest(req3); got != "" {
		t.Errorf("no ticket should be empty, got %q", got)
	}

	// query takes precedence over subprotocol
	req4 := httptest.NewRequest(http.MethodGet, "/api/remote/guacamole?ticket=q", nil)
	req4.Header.Set("Sec-WebSocket-Protocol", "s")
	if got := guacTicketFromRequest(req4); got != "q" {
		t.Errorf("query must win: got %q", got)
	}
}

// ---------- Rejection paths of the REST ticket handler ----------

func newGuacTestHandler(t *testing.T) (*GuacamoleHandler, *gin.Engine) {
	t.Helper()
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	tickets := remoteticket.NewManager()
	t.Cleanup(tickets.Stop)
	reg, _ := newRegistry(t)
	h := NewGuacamoleHandler(db, reg, tickets, "127.0.0.1:4822", "", "", "")
	r := gin.New()
	r.POST("/api/remote/tickets", h.HandleTicketCreate)
	return h, r
}

func TestHandleTicketCreateValidation(t *testing.T) {
	_, r := newGuacTestHandler(t)

	// Invalid protocol
	w := httptest.NewRecorder()
	req := httptest.NewRequest(http.MethodPost, "/api/remote/tickets",
		strings.NewReader(`{"agentId":"a1","protocol":"telnet"}`))
	req.Header.Set("Content-Type", "application/json")
	c, _ := gin.CreateTestContext(w)
	c.Request = req
	r.ServeHTTP(w, req)
	if w.Code != http.StatusBadRequest {
		t.Fatalf("bad protocol: got %d want 400 (%s)", w.Code, w.Body.String())
	}
}

// ---------- Phase two: file transfer / recording params (design §15/§16) ----------

func TestGuacApplyFileTransfer(t *testing.T) {
	// SSH: SFTP always on (§15 — auth still lives at the SSH credential layer)
	ssh := map[string]string{}
	guacApplyFileTransfer("ssh", ssh, "/wingman-drive")
	if ssh["enable-sftp"] != "true" {
		t.Errorf("ssh must enable sftp: %v", ssh)
	}
	if _, ok := ssh["enable-drive"]; ok {
		t.Errorf("ssh must not carry drive params: %v", ssh)
	}

	// RDP: virtual drive dual params, drive-path injected from config
	rdp := map[string]string{}
	guacApplyFileTransfer("rdp", rdp, "/data/drive")
	if rdp["enable-drive"] != "true" || rdp["drive-path"] != "/data/drive" {
		t.Errorf("rdp drive params wrong: %v", rdp)
	}

	// VNC: RFB has no file channel, zero injection
	vnc := map[string]string{}
	guacApplyFileTransfer("vnc", vnc, "/wingman-drive")
	if len(vnc) != 0 {
		t.Errorf("vnc must have no file transfer params: %v", vnc)
	}
}

func TestGuacRecordingName(t *testing.T) {
	// Normal agentID kept verbatim
	if got := guacRecordingName("agent-01", "sess1234"); got != "agent-01-sess1234.mjs" {
		t.Errorf("plain agent id: got %q", got)
	}
	// Path injection characters all sanitized to underscores (recording names enter the shared-volume filesystem)
	if got := guacRecordingName("../../etc", "s"); got != ".._.._etc-s.mjs" {
		t.Errorf("path chars must be sanitized: got %q", got)
	}
	if got := guacRecordingName("a/b\\c:d", "s"); got != "a_b_c_d-s.mjs" {
		t.Errorf("separators must be sanitized: got %q", got)
	}
	// No separator left after sanitizing is safe ("___" is a legal filename, no extra fallback needed)
	if got := guacRecordingName("///", "s"); got != "___-s.mjs" {
		t.Errorf("all-sanitized id must have no separators: got %q", got)
	}
	if got := guacRecordingName("..", "s"); got != "agent-s.mjs" {
		t.Errorf("dotdot id must fall back: got %q", got)
	}
}

func TestGuacApplyRecording(t *testing.T) {
	table := map[string]string{}
	guacApplyRecording(table, "/recordings", "agent-1-sess-9.mjs")
	if table["recording-path"] != "/recordings" || table["recording-name"] != "agent-1-sess-9.mjs" {
		t.Errorf("recording paths wrong: %v", table)
	}
	if table["create-recording-path"] != "true" {
		t.Errorf("create-recording-path must be true: %v", table)
	}
	// Safe default: never record keystrokes (§16 — plaintext passwords appearing in recordings are a leak source)
	if table["recording-include-keys"] != "false" {
		t.Errorf("recording-include-keys must stay false: %v", table)
	}
	// Mouse trajectory is kept (key troubleshooting information)
	if table["recording-exclude-mouse"] != "false" {
		t.Errorf("recording-exclude-mouse must stay false: %v", table)
	}
}

func TestHandleTicketCreateRecordValidation(t *testing.T) {
	// Recording not configured (both recordingPath/recordingDir empty):
	// record=true returns 400 and the error message points at the two env vars
	_, r := newGuacTestHandler(t)
	w := httptest.NewRecorder()
	req := httptest.NewRequest(http.MethodPost, "/api/remote/tickets",
		strings.NewReader(`{"agentId":"a1","protocol":"vnc","record":true}`))
	req.Header.Set("Content-Type", "application/json")
	r.ServeHTTP(w, req)
	if w.Code != http.StatusBadRequest {
		t.Fatalf("record without config: got %d want 400 (%s)", w.Code, w.Body.String())
	}
	if !strings.Contains(w.Body.String(), "recording not configured") {
		t.Errorf("error should explain recording config: %s", w.Body.String())
	}
}
