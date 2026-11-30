package handlers

// Mock guacd gateway handshake tests: spin up a fake guacd (TCP) speaking the
// Guacamole wire protocol, walk the full path from REST ticket to WS tunnel,
// and verify the gateway's positionally-aligned connect argument injection:
// SFTP (ssh) / virtual drive (rdp) / recording (record ticket).
//
// The real guacd protocol chain is covered by integration/guacd_e2e_test.go,
// gated by WINGMAN_GUACD_E2E=1 (needs the container stack, see
// testdata/guacd-e2e-compose.yml); this file verifies gateway-side handshake
// argument orchestration — the two are complementary.

import (
	"bufio"
	"encoding/json"
	"fmt"
	"net"
	"net/http"
	"net/http/httptest"
	"strconv"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/rbac"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/remoteticket"
	"github.com/gin-gonic/gin"
	"github.com/gorilla/websocket"
)

// ---------- Fake guacd: select → args → size+connect → error ----------

// mockGuacd is a fake guacd for one TCP connection: replays the given args
// list, captures connect values positionally, then ends the session with an
// error instruction (which the gateway forwards to the WS client).
type mockGuacd struct {
	ln       net.Listener
	argsList []string // arg names replayed after select (leading version segment included)

	// postConnect is optional: after the handshake it replaces the default
	// error ending and keeps exchanging instructions on the real connection
	// (used by object stream pass-through tests; nil keeps original behavior).
	postConnect func(conn net.Conn, rd *bufio.Reader)

	mu            sync.Mutex
	selectProto   string
	connectValues []string
	handshakeDone chan struct{}
}

// guacRealSSHArgs is guacd 1.5.5's real args list for select ssh (39 segments,
// same source as TestGuacApplyVersionArg; includes enable-sftp and all
// recording-* names).
var guacRealSSHArgs = []string{
	"VERSION_1_5_0", "hostname", "host-key", "port", "username", "password",
	"font-name", "font-size", "enable-sftp", "sftp-root-directory",
	"sftp-disable-download", "sftp-disable-upload", "private-key", "passphrase",
	"color-scheme", "command", "typescript-path", "typescript-name",
	"create-typescript-path", "recording-path", "recording-name",
	"recording-exclude-output", "recording-exclude-mouse", "recording-include-keys",
	"create-recording-path", "read-only", "server-alive-interval", "backspace",
	"terminal-type", "scrollback", "locale", "timezone", "disable-copy",
	"disable-paste", "wol-send-packet", "wol-mac-addr", "wol-broadcast-addr",
	"wol-udp-port", "wol-wait-time",
}

// guacRDPArgsWithDrive is an rdp args list containing file transfer and
// recording names (a subset of real guacd's rdp list — the full list is about
// 70 segments; only the positions under test are kept here).
var guacRDPArgsWithDrive = []string{
	"VERSION_1_5_0", "hostname", "port", "domain", "username", "password",
	"security", "ignore-cert", "color-depth", "width", "height", "read-only",
	"enable-drive", "drive-path", "create-drive-path", "recording-path",
	"recording-name", "create-recording-path", "recording-include-keys",
	"disable-audio", "disable-gfx",
}

// guacVNCArgs is the vnc args list (no file transfer names at all — RFB has
// no file channel).
var guacVNCArgs = []string{
	"VERSION_1_5_0", "hostname", "port", "password", "color-depth", "read-only",
	"recording-path", "recording-name", "clip-channel",
}

func startMockGuacd(t *testing.T, argsList []string) *mockGuacd {
	t.Helper()
	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatalf("listen mock guacd: %v", err)
	}
	m := &mockGuacd{ln: ln, argsList: argsList, handshakeDone: make(chan struct{})}
	go m.serveOne()
	t.Cleanup(func() { _ = ln.Close() })
	return m
}

// serveOne serves one connection: runs a full handshake (select/args/size/
// connect), records connect values positionally, and ends with an error
// instruction.
func (m *mockGuacd) serveOne() {
	conn, err := m.ln.Accept()
	if err != nil {
		return
	}
	defer conn.Close()
	_ = conn.SetDeadline(time.Now().Add(10 * time.Second))
	rd := bufio.NewReader(conn)

	selectFrame, err := readGuacInstruction(rd)
	if err != nil {
		return
	}
	proto, ok := guacInstructionArg(selectFrame, 0)
	if !ok {
		return
	}

	// Replay the args list (leading version segment, like real guacd)
	args := guacEncodeForTest("args", m.argsList...)
	if _, err := conn.Write([]byte(args)); err != nil {
		return
	}

	// Read size (content ignored) and connect
	if _, err := readGuacInstruction(rd); err != nil {
		return
	}
	connectFrame, err := readGuacInstruction(rd)
	if err != nil {
		return
	}
	values := make([]string, len(m.argsList))
	for i := range m.argsList {
		v, ok := guacInstructionArg(connectFrame, i)
		if !ok {
			return // not enough connect segments: positional alignment broken
		}
		values[i] = v
	}

	m.mu.Lock()
	m.selectProto = proto
	m.connectValues = values
	m.mu.Unlock()
	close(m.handshakeDone)

	// Custom ending: object stream pass-through tests keep exchanging
	// instructions on the real connection
	if m.postConnect != nil {
		m.postConnect(conn, rd)
		return
	}

	// End with an error instruction (gateway forwards it verbatim over WS;
	// closing TCP afterwards triggers session cleanup)
	_, _ = conn.Write([]byte(guacEncodeForTest("error", "mock-end")))
}

// snapshot returns the captured select protocol and connect values.
func (m *mockGuacd) snapshot() (string, []string) {
	m.mu.Lock()
	defer m.mu.Unlock()
	out := make([]string, len(m.connectValues))
	copy(out, m.connectValues)
	return m.selectProto, out
}

// ---------- Guacamole instruction parsing for tests (independent of the
// production implementation, cross-validation) ----------

// readGuacInstruction reads one instruction terminated by ';'.
func readGuacInstruction(rd *bufio.Reader) (string, error) {
	s, err := rd.ReadString(';')
	if err != nil {
		return "", err
	}
	return strings.TrimSuffix(s, ";"), nil
}

// guacInstructionArg is an independent positional argument getter: i=0 is the
// first argument segment (after the opcode). Written separately from the
// production guacParseArgs/buildConnectValues to cross-validate positional
// alignment.
func guacInstructionArg(frame string, i int) (string, bool) {
	parts := strings.Split(frame, ",")
	// parts[0] is the opcode segment; arguments start at parts[1]
	idx := i + 1
	if idx >= len(parts) {
		return "", false
	}
	p := parts[idx]
	dot := strings.Index(p, ".")
	if dot < 0 {
		return "", false
	}
	want, err := strconv.Atoi(p[:dot])
	if err != nil || want != len(p[dot+1:]) {
		return "", false // length prefix mismatch: invalid frame
	}
	return p[dot+1:], true
}

// guacEncodeForTest is the test-side independent encoder.
func guacEncodeForTest(opcode string, args ...string) string {
	var b strings.Builder
	fmt.Fprintf(&b, "%d.%s", len(opcode), opcode)
	for _, a := range args {
		fmt.Fprintf(&b, ",%d.%s", len(a), a)
	}
	b.WriteByte(';')
	return b.String()
}

// ---------- Full chain: REST ticket → WS → mock guacd ----------

// guacMockEnv is the full test environment: DB (seeded + admin), registry
// (agent pointing at localhost), a gateway aimed at the mock guacd, ticket
// routes behind asAdmin, and a bare WS route.
type guacMockEnv struct {
	srv     *httptest.Server
	recDir  string
	agentID string
}

func newGuacMockEnv(t *testing.T, guacdAddr, drivePath, recordingPath, recordingDir string) *guacMockEnv {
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
	h := NewGuacamoleHandler(db, reg, tickets, guacdAddr, drivePath, recordingPath, recordingDir)

	r := gin.New()
	api := r.Group("/api", asAdmin(admin.ID))
	api.POST("/remote/tickets", h.HandleTicketCreate)
	r.GET("/api/remote/guacamole", h.HandleWS)

	srv := httptest.NewServer(r)
	t.Cleanup(srv.Close)

	return &guacMockEnv{srv: srv, recDir: recordingDir, agentID: "guac-agent"}
}

// requestTicket requests a ticket over REST and returns the ticket ID.
func (e *guacMockEnv) requestTicket(t *testing.T, body string) string {
	t.Helper()
	w := httptest.NewRecorder()
	req := httptest.NewRequest(http.MethodPost, "/api/remote/tickets", strings.NewReader(body))
	req.Header.Set("Content-Type", "application/json")
	req.Host = e.srv.URL // httptest request goes straight to the router, no real network needed
	e.srv.Config.Handler.ServeHTTP(w, req)
	if w.Code != http.StatusOK {
		t.Fatalf("ticket request: got %d want 200 (%s)", w.Code, w.Body.String())
	}
	var resp struct {
		Data struct {
			Ticket string `json:"ticket"`
		} `json:"data"`
	}
	if err := json.Unmarshal(w.Body.Bytes(), &resp); err != nil {
		t.Fatalf("decode ticket response: %v", err)
	}
	if resp.Data.Ticket == "" {
		t.Fatalf("no ticket in response: %s", w.Body.String())
	}
	return resp.Data.Ticket
}

// dialAndWaitHandshake dials the WS tunnel, waits for the mock guacd to finish
// its handshake, and returns the captured values.
func dialAndWaitHandshake(t *testing.T, e *guacMockEnv, ticket string, m *mockGuacd) []string {
	t.Helper()
	dialer := websocket.Dialer{HandshakeTimeout: 5 * time.Second}
	wsURL := "ws" + strings.TrimPrefix(e.srv.URL, "http") + "/api/remote/guacamole?ticket=" + ticket
	conn, _, err := dialer.Dial(wsURL, nil)
	if err != nil {
		t.Fatalf("ws dial: %v", err)
	}
	defer conn.Close()

	// First frame must be the tunnel UUID (empty-opcode internal instruction,
	// not forwarded to guacd)
	_ = conn.SetReadDeadline(time.Now().Add(5 * time.Second))
	_, first, err := conn.ReadMessage()
	if err != nil {
		t.Fatalf("read uuid frame: %v", err)
	}
	if !strings.HasPrefix(string(first), "0.,") {
		t.Fatalf("first frame should be tunnel uuid, got %q", first)
	}

	select {
	case <-m.handshakeDone:
	case <-time.After(5 * time.Second):
		t.Fatalf("mock guacd handshake did not complete")
	}
	proto, values := m.snapshot()
	if proto == "" {
		t.Fatalf("mock guacd did not observe select")
	}
	return values
}

// positionalByName fetches the connect value for an args list name.
func positionalByName(argsList []string, values []string, name string) string {
	for i, n := range argsList {
		if n == name && i < len(values) {
			return values[i]
		}
	}
	return "" // name not in the list (protocol unsupported) = empty-string placeholder
}

// dbOf is the DB behind the test routes (for audit assertions) — injected via
// the handler's shared constructor.
func TestGuacGatewaySSHHandshakeInjectsSFTPAndRecording(t *testing.T) {
	m := startMockGuacd(t, guacRealSSHArgs)
	env := newGuacMockEnv(t, m.ln.Addr().String(), "/drive-x", "/rec-guacd", t.TempDir())

	ticket := env.requestTicket(t, `{"agentId":"guac-agent","protocol":"ssh","username":"u","password":"p","record":true}`)
	values := dialAndWaitHandshake(t, env, ticket, m)

	// Positional alignment: value count equals list length
	if len(values) != len(guacRealSSHArgs) {
		t.Fatalf("connect values (%d) must align with args (%d)", len(values), len(guacRealSSHArgs))
	}
	if values[0] != "VERSION_1_5_0" {
		t.Errorf("version echo missing: %q", values[0])
	}
	// §15: SFTP is always on for SSH
	if got := positionalByName(guacRealSSHArgs, values, "enable-sftp"); got != "true" {
		t.Errorf("enable-sftp must be true, got %q", got)
	}
	// §16: recording dual-path injection + safe defaults
	if got := positionalByName(guacRealSSHArgs, values, "recording-path"); got != "/rec-guacd" {
		t.Errorf("recording-path wrong: %q", got)
	}
	if got := positionalByName(guacRealSSHArgs, values, "recording-include-keys"); got != "false" {
		t.Errorf("recording-include-keys must be false, got %q", got)
	}
	name := positionalByName(guacRealSSHArgs, values, "recording-name")
	if !strings.HasPrefix(name, "guac-agent-") || !strings.HasSuffix(name, ".mjs") {
		t.Errorf("recording-name pattern wrong: %q", name)
	}
}

func TestGuacGatewayRDPHandshakeInjectsDrive(t *testing.T) {
	m := startMockGuacd(t, guacRDPArgsWithDrive)
	env := newGuacMockEnv(t, m.ln.Addr().String(), "/drive-x", "/rec-guacd", "")

	ticket := env.requestTicket(t, `{"agentId":"guac-agent","protocol":"rdp"}`)
	values := dialAndWaitHandshake(t, env, ticket, m)

	if got := positionalByName(guacRDPArgsWithDrive, values, "enable-drive"); got != "true" {
		t.Errorf("enable-drive must be true, got %q", got)
	}
	if got := positionalByName(guacRDPArgsWithDrive, values, "drive-path"); got != "/drive-x" {
		t.Errorf("drive-path wrong: %q", got)
	}
	// No record ticket means no recording params injected (empty-string placeholder)
	if got := positionalByName(guacRDPArgsWithDrive, values, "recording-path"); got != "" {
		t.Errorf("recording-path must be empty without record ticket, got %q", got)
	}
}

func TestGuacGatewayVNCHasNoFileTransferParams(t *testing.T) {
	m := startMockGuacd(t, guacVNCArgs)
	env := newGuacMockEnv(t, m.ln.Addr().String(), "/drive-x", "/rec-guacd", t.TempDir())

	// The vnc list has no file channel parameter slots; recording is still
	// injected (the vnc list contains recording-*)
	ticket := env.requestTicket(t, `{"agentId":"guac-agent","protocol":"vnc","record":true}`)
	values := dialAndWaitHandshake(t, env, ticket, m)

	if got := positionalByName(guacVNCArgs, values, "recording-path"); got != "/rec-guacd" {
		t.Errorf("vnc recording-path wrong: %q", got)
	}
	// The VNC list has no enable-sftp/enable-drive slots at all —
	// positionalByName returns an empty string (placeholder); asserting they
	// are absent from the list verifies "impossible at the protocol layer"
	for _, absent := range []string{"enable-sftp", "enable-drive", "drive-path"} {
		for _, n := range guacVNCArgs {
			if n == absent {
				t.Errorf("vnc args must not contain %q", absent)
			}
		}
	}
}
