// Guacamole pixel-plane end-to-end link tests (three protocols).
//
// Prerequisites (skipped by default; runs only when explicitly enabled):
//
//	export WINGMAN_GUACD_E2E=1
//	export WINGMAN_GUACD_E2E_GUACD=127.0.0.1:4822   # optional, loopback default
//
// Target endpoints (brought up in one shot by integration/testdata/guacd-e2e-compose.yml):
//   - SSH  127.0.0.1:2222  in-repo built wingman-e2e-sshd (debian+openssh-server, test/test)
//   - VNC  127.0.0.1:5901  in-repo built wingman-e2e-vnc (ubuntu+TigerVNC+xfce, password headless)
//   - RDP  127.0.0.1:3389  in-repo built wingman-e2e-xrdp (ubuntu+xrdp+xfce, ubuntu/ubuntu)
//
// Each link asserts: REST ticket -> WS upgrade -> tunnel UUID -> guacd ready (protocol
// translation session established) -> data instruction stream (SSH terminal pipe /
// VNC+RDP pixel drawing), i.e. guacd has transcoded the backend protocol into the
// Guacamole instruction stream.
package integration

import (
	"encoding/json"
	"net/http"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/gorilla/websocket"
)

const guacE2EAgentID = "guac-e2e-agent"

// requireGuacE2E is the shared environment gate.
func requireGuacE2E(t *testing.T) {
	t.Helper()
	if os.Getenv("WINGMAN_GUACD_E2E") != "1" {
		t.Skip("set WINGMAN_GUACD_E2E=1 and run testdata/guacd-e2e-compose.yml targets to enable")
	}
}

// readGuacFrame reads one WS text frame with a timeout.
func readGuacFrame(t *testing.T, conn *websocket.Conn, timeout time.Duration) string {
	t.Helper()
	_ = conn.SetReadDeadline(time.Now().Add(timeout))
	_, data, err := conn.ReadMessage()
	if err != nil {
		t.Fatalf("read ws frame: %v", err)
	}
	return string(data)
}

// guacCollectFrames reads frames until the predicate hits or the deadline expires; returns
// every frame received. gorilla constraint: any failed read (including a deadline timeout)
// poisons the connection and further reads are forbidden, so the deadline is set once to the
// total timeout and the loop does no deadline-extension reads.
func guacCollectFrames(t *testing.T, conn *websocket.Conn, timeout time.Duration, hit func(string) bool) []string {
	t.Helper()
	_ = conn.SetReadDeadline(time.Now().Add(timeout))
	var got []string
	for {
		_, data, err := conn.ReadMessage()
		if err != nil {
			t.Fatalf("stopped waiting for frame after %d frames: %v; tail: %v",
				len(got), err, tailOf(got, 10))
		}
		frame := string(data)
		got = append(got, frame)
		if hit(frame) {
			return got
		}
	}
}

func tailOf(frames []string, n int) []string {
	if len(frames) <= n {
		return frames
	}
	return frames[len(frames)-n:]
}

// guacReadyHit matches the ready instruction (guacd session established).
func guacReadyHit(frame string) bool {
	return strings.HasPrefix(frame, "5.ready,")
}

// guacSetupChain is the shared setup across the full link: register a simAgent over real TCP
// (through the full FrameListener path; once registered it carries the proxy data plane
// proxy.* -- the relay target is dialed by the agent side to the container endpoint on
// loopback) -> admin login -> ticket -> WS upgrade -> read tunnel UUID.
func guacSetupChain(t *testing.T, env *testEnv, protocol string, port int, username, password string) *websocket.Conn {
	t.Helper()

	newSimAgent(t, env.agentAddr, guacE2EAgentID, "guac-e2e-host", nil)

	token := env.login(t, "admin")
	res := env.do(t, http.MethodPost, "/api/remote/tickets", token, map[string]any{
		"agentId":  guacE2EAgentID,
		"protocol": protocol,
		"port":     port,
		"username": username,
		"password": password,
		"readOnly": false,
		"width":    1024,
		"height":   768,
	})
	if res.Status != http.StatusOK {
		t.Fatalf("%s: ticket request: %d %s", protocol, res.Status, res.Body)
	}
	resp := decodeJSON(t, res.Body)
	ticketID, _ := resp["data"].(map[string]any)["ticket"].(string)
	if ticketID == "" {
		t.Fatalf("%s: no ticket in response: %s", protocol, res.Body)
	}

	wsURL := "ws" + strings.TrimPrefix(env.httpSrv.URL, "http") + "/api/remote/guacamole?ticket=" + ticketID
	dialer := websocket.Dialer{HandshakeTimeout: 10 * time.Second}
	conn, _, err := dialer.Dial(wsURL, nil)
	if err != nil {
		t.Fatalf("%s: ws dial: %v", protocol, err)
	}
	t.Cleanup(func() { _ = conn.Close() })

	// First frame must be the tunnel UUID (internal instruction with empty opcode)
	first := readGuacFrame(t, conn, 5*time.Second)
	if !strings.HasPrefix(first, "0.,32.") {
		t.Fatalf("%s: first frame should be tunnel uuid, got %q", protocol, first)
	}
	return conn
}

// decodeJSON is a minimal JSON expansion (for e2e assertions).
func decodeJSON(t *testing.T, raw []byte) map[string]any {
	t.Helper()
	var m map[string]any
	if err := json.Unmarshal(raw, &m); err != nil {
		t.Fatalf("decode json %s: %v", raw, err)
	}
	return m
}

// ---------- three-protocol links ----------

func TestGuacdE2ESSHLink(t *testing.T) {
	requireGuacE2E(t)
	env := newTestEnv(t)
	conn := guacSetupChain(t, env, "ssh", 2222, "test", "test")

	// ready: guacd has connected to sshd and the protocol translation session is established
	guacCollectFrames(t, conn, 20*time.Second, guacReadyHit)
	// Terminal data stream: SSH has no pixels, so the transcoded output is pipe (stdout) instructions
	guacCollectFrames(t, conn, 15*time.Second, func(f string) bool {
		return strings.HasPrefix(f, "4.pipe,") || strings.HasPrefix(f, "4.size,")
	})
}

func TestGuacdE2EVNCLink(t *testing.T) {
	requireGuacE2E(t)
	env := newTestEnv(t)
	conn := guacSetupChain(t, env, "vnc", 5901, "", "headless")

	guacCollectFrames(t, conn, 20*time.Second, guacReadyHit)
	// Pixel-plane transcoding evidence: RFB framebuffer updates translated into drawing instructions
	guacCollectFrames(t, conn, 15*time.Second, func(f string) bool {
		return strings.HasPrefix(f, "3.img,") || strings.HasPrefix(f, "3.png,") ||
			strings.HasPrefix(f, "4.rect,") || strings.HasPrefix(f, "4.copy,") ||
			strings.HasPrefix(f, "4.cfill,") || strings.HasPrefix(f, "6.avatar,")
	})
}

func TestGuacdE2ERDPLink(t *testing.T) {
	requireGuacE2E(t)
	env := newTestEnv(t)
	conn := guacSetupChain(t, env, "rdp", 3389, "ubuntu", "ubuntu")

	// xrdp's first session setup is slow (X session startup); give both ready and the first drawing frame generous windows
	guacCollectFrames(t, conn, 40*time.Second, guacReadyHit)
	guacCollectFrames(t, conn, 40*time.Second, func(f string) bool {
		return strings.HasPrefix(f, "3.img,") || strings.HasPrefix(f, "3.png,") ||
			strings.HasPrefix(f, "4.rect,") || strings.HasPrefix(f, "4.copy,") ||
			strings.HasPrefix(f, "4.cfill,") || strings.HasPrefix(f, "6.avatar,")
	})
}

// ---------- rejection paths (no guacd dependency) ----------

func TestGuacE2ETicketRejectsUnknownAgent(t *testing.T) {
	env := newTestEnv(t)
	token := env.login(t, "admin")
	res := env.do(t, http.MethodPost, "/api/remote/tickets", token, map[string]any{
		"agentId":  "no-such-agent",
		"protocol": "vnc",
	})
	if res.Status != http.StatusNotFound {
		t.Fatalf("unknown agent: got %d want 404 (%s)", res.Status, res.Body)
	}
}

func TestGuacE2ETicketRejectsBadProtocol(t *testing.T) {
	env := newTestEnv(t)
	token := env.login(t, "admin")
	env.registry.Register(guacE2EAgentID, "h", "127.0.0.1", nil)
	res := env.do(t, http.MethodPost, "/api/remote/tickets", token, map[string]any{
		"agentId":  guacE2EAgentID,
		"protocol": "ftp",
	})
	if res.Status != http.StatusBadRequest {
		t.Fatalf("bad protocol: got %d want 400 (%s)", res.Status, res.Body)
	}
}

func TestGuacE2EWSRejectsInvalidTicket(t *testing.T) {
	env := newTestEnv(t)
	wsURL := "ws" + strings.TrimPrefix(env.httpSrv.URL, "http") + "/api/remote/guacamole?ticket=bogus"
	dialer := websocket.Dialer{HandshakeTimeout: 5 * time.Second}
	_, resp, err := dialer.Dial(wsURL, nil)
	if err == nil {
		t.Fatalf("bogus ticket should be rejected")
	}
	if resp != nil && resp.StatusCode != http.StatusUnauthorized {
		t.Fatalf("bogus ticket: got %d want 401", resp.StatusCode)
	}
}
