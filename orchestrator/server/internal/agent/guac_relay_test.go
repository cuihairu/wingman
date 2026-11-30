package agent

import (
	"bytes"
	"encoding/base64"
	"encoding/json"
	"errors"
	"io"
	"net"
	"sync"
	"sync/atomic"
	"testing"
	"time"
)

// guac_relay loopback end-to-end and error branches: the relay is the critical
// path forwarding Guacamole sessions to targets; the teardown semantics (guacd
// side sees an immediate failure rather than hanging until timeout) are pinned
// branch by branch. All traffic runs over local loopback TCP, no external deps.

// relaySendRecorder records Notify frames the relay sends toward the agent
// (channel preserves order); when fail is set it simulates an agent link
// outage (send failure).
type relaySendRecorder struct {
	fail atomic.Bool
	ch   chan map[string]any
}

func newRelaySendRecorder() *relaySendRecorder {
	return &relaySendRecorder{ch: make(chan map[string]any, 64)}
}

func (s *relaySendRecorder) send(_ string, msgType string, data map[string]any) error {
	if s.fail.Load() {
		return errors.New("agent link down")
	}
	m := map[string]any{"type": msgType}
	for k, v := range data {
		m[k] = v
	}
	s.ch <- m
	return nil
}

func waitForFrame(t *testing.T, ch <-chan map[string]any, msgType string) map[string]any {
	t.Helper()
	deadline := time.After(2 * time.Second)
	for {
		select {
		case f := <-ch:
			if f["type"] == msgType {
				return f
			}
		case <-deadline:
			t.Fatalf("timeout waiting for %s frame", msgType)
		}
	}
}

func dialRelay(t *testing.T, addr string) net.Conn {
	t.Helper()
	c, err := net.DialTimeout("tcp", addr, time.Second)
	if err != nil {
		t.Fatalf("dial relay %s: %v", addr, err)
	}
	return c
}

// expectClosed asserts the guacd-side connection gets closed by the server
// within the deadline (the externally visible form of the teardown semantics).
func expectClosed(t *testing.T, c net.Conn, what string) {
	t.Helper()
	_ = c.SetReadDeadline(time.Now().Add(2 * time.Second))
	if _, err := c.Read(make([]byte, 16)); err == nil {
		t.Fatalf("%s: connection should be torn down, still readable", what)
	}
}

func TestGuacRelayEndToEndLoopback(t *testing.T) {
	rec := newRelaySendRecorder()
	const proxyID = "guac:e2e-1"
	r, addr, err := StartGuacRelay("agent-e2e", proxyID, "127.0.0.1:22", rec.send)
	if err != nil {
		t.Fatalf("start relay: %v", err)
	}
	defer r.Close()

	guacd := dialRelay(t, addr)
	defer guacd.Close()

	// Registration precedes data: proxy.new carries the target and connId
	newFrame := waitForFrame(t, rec.ch, "proxy.new")
	if newFrame["proxyId"] != proxyID || newFrame["target"] != "127.0.0.1:22" || newFrame["proxyType"] != "tcp" {
		t.Fatalf("proxy.new shape: %+v", newFrame)
	}
	connID, _ := newFrame["connId"].(string)
	if connID == "" {
		t.Fatalf("proxy.new missing connId: %+v", newFrame)
	}

	// guacd -> relay -> proxy.data (base64 payload; regression surface for the
	// read-buffer copy race)
	payload := []byte("hello-from-guacd")
	if _, err := guacd.Write(payload); err != nil {
		t.Fatalf("write to relay: %v", err)
	}
	dataFrame := waitForFrame(t, rec.ch, "proxy.data")
	if dataFrame["connId"] != connID || dataFrame["proxyId"] != proxyID {
		t.Fatalf("proxy.data routing fields: %+v", dataFrame)
	}
	got, err := base64.StdEncoding.DecodeString(dataFrame["data"].(string))
	if err != nil || !bytes.Equal(got, payload) {
		t.Fatalf("payload mismatch: %q %v", got, err)
	}

	// agent -> guacd return path (handleNotify routes proxy.data into guacRelayDeliver)
	if err := guacRelayDeliver(proxyID, connID, []byte("reply")); err != nil {
		t.Fatalf("deliver: %v", err)
	}
	_ = guacd.SetReadDeadline(time.Now().Add(2 * time.Second))
	back := make([]byte, 5)
	if _, err := io.ReadFull(guacd, back); err != nil || string(back) != "reply" {
		t.Fatalf("guacd side read: %q %v", back, err)
	}

	// Clean guacd-side disconnect -> pump exits via the EOF branch -> proxy.close("guacd closed")
	_ = guacd.Close()
	closeFrame := waitForFrame(t, rec.ch, "proxy.close")
	if closeFrame["connId"] != connID || closeFrame["reason"] != "guacd closed" {
		t.Fatalf("proxy.close on EOF: %+v", closeFrame)
	}
}

func TestGuacRelaySendFailureTearsDown(t *testing.T) {
	rec := newRelaySendRecorder()
	r, addr, err := StartGuacRelay("agent-e2e", "guac:e2e-2", "127.0.0.1:22", rec.send)
	if err != nil {
		t.Fatalf("start relay: %v", err)
	}
	defer r.Close()

	// proxy.new fails right away: guacd-side connect manifests as a torn-down
	// connection (not hanging until timeout)
	rec.fail.Store(true)
	g1 := dialRelay(t, addr)
	expectClosed(t, g1, "proxy.new failure")

	// Mid-stream proxy.data failure: the pump exits and tears down the link
	rec.fail.Store(false)
	g2 := dialRelay(t, addr)
	waitForFrame(t, rec.ch, "proxy.new")
	rec.fail.Store(true)
	if _, err := g2.Write([]byte("x")); err != nil {
		t.Fatalf("write: %v", err)
	}
	expectClosed(t, g2, "pump send failure")

	// Non-EOF read error (hard RST): same teardown path plus agent notification
	rec.fail.Store(false)
	g3 := dialRelay(t, addr).(*net.TCPConn)
	waitForFrame(t, rec.ch, "proxy.new")
	_ = g3.SetLinger(0) // closing sends RST, so the relay Read gets ECONNRESET instead of EOF
	_ = g3.Close()
	closeFrame := waitForFrame(t, rec.ch, "proxy.close")
	if closeFrame["reason"] != "guacd closed" {
		t.Fatalf("read-error teardown should notify agent: %+v", closeFrame)
	}
}

func TestGuacRelayRoutingErrors(t *testing.T) {
	// Unknown relay: deliver errors, close/error stay silent (no log noise)
	if err := guacRelayDeliver("guac:ghost", "c", []byte("x")); err == nil {
		t.Fatal("deliver to unknown relay should error")
	}
	guacRelayHandleClose("guac:ghost", "c", "x")
	guacRelayHandleError("guac:ghost", "c", "x")

	rec := newRelaySendRecorder()
	r, addr, err := StartGuacRelay("agent-rt", "guac:rt-1", "127.0.0.1:22", rec.send)
	if err != nil {
		t.Fatalf("start relay: %v", err)
	}
	defer r.Close()

	g1 := dialRelay(t, addr)
	defer g1.Close()
	connID, _ := waitForFrame(t, rec.ch, "proxy.new")["connId"].(string)

	if err := guacRelayDeliver("guac:rt-1", "no-such-conn", []byte("x")); err == nil {
		t.Fatal("deliver to unknown conn should error")
	}

	// Agent target dial failure (with connId): tear down only that connection and notify the agent
	guacRelayHandleError("guac:rt-1", connID, "dial refused")
	expectClosed(t, g1, "single-conn error")
	closeFrame := waitForFrame(t, rec.ch, "proxy.close")
	if closeFrame["reason"] != "agent dial failed: dial refused" {
		t.Fatalf("dial-failure close reason: %+v", closeFrame)
	}

	// Agent-side target disconnect: the guacd-side connection is torn down the same way
	g2 := dialRelay(t, addr)
	defer g2.Close()
	connID2, _ := waitForFrame(t, rec.ch, "proxy.new")["connId"].(string)
	guacRelayHandleClose("guac:rt-1", connID2, "target died")
	expectClosed(t, g2, "agent-side close")
	if f := waitForFrame(t, rec.ch, "proxy.close"); f["connId"] != connID2 {
		t.Fatalf("close frame conn mismatch: %+v", f)
	}
}

func TestGuacRelayErrorWithoutConnIDDropsRelay(t *testing.T) {
	rec := newRelaySendRecorder()
	r, addr, err := StartGuacRelay("agent-rt", "guac:rt-2", "127.0.0.1:22", rec.send)
	if err != nil {
		t.Fatalf("start relay: %v", err)
	}
	defer r.Close()

	g := dialRelay(t, addr)
	defer g.Close()
	waitForFrame(t, rec.ch, "proxy.new")

	// An error without connId cannot be located -> the whole relay is torn down
	// (removed from the registry + listener closed)
	guacRelayHandleError("guac:rt-2", "", "agent broke")
	if guacRelayLookup("guac:rt-2") != nil {
		t.Fatal("relay should be deregistered after unlocated error")
	}
	r.Close() // idempotent: a repeated Close must not panic
}

// ---------- proxy.* frame entry points on agentConn (handleNotify routing branches) ----------

func TestAgentConnProxyFrameRouting(t *testing.T) {
	rec := newRelaySendRecorder()
	r, addr, err := StartGuacRelay("agent-ac", "guac:ac-1", "127.0.0.1:22", rec.send)
	if err != nil {
		t.Fatalf("start relay: %v", err)
	}
	defer r.Close()

	g := dialRelay(t, addr)
	defer g.Close()
	connID, _ := waitForFrame(t, rec.ch, "proxy.new")["connId"].(string)

	ac := &agentConn{id: "proxy-rt"} // the three handlers only consume msg, never touch conn
	// Missing proxyId/connId -> dropped
	ac.handleProxyData(map[string]any{"proxyId": "guac:ac-1"})
	// Unknown prefix -> dropped (extension point for later consumers such as port forwarding)
	ac.handleProxyData(map[string]any{"proxyId": "pfwd:1", "connId": connID, "data": "aGk="})
	// Bad base64 -> dropped
	ac.handleProxyData(map[string]any{"proxyId": "guac:ac-1", "connId": connID, "data": "not-base64!!"})
	// Normal delivery: bytes land on the guacd side
	ac.handleProxyData(map[string]any{"proxyId": "guac:ac-1", "connId": connID,
		"data": base64.StdEncoding.EncodeToString([]byte("down-link"))})
	_ = g.SetReadDeadline(time.Now().Add(2 * time.Second))
	buf := make([]byte, len("down-link"))
	if _, err := io.ReadFull(g, buf); err != nil || string(buf) != "down-link" {
		t.Fatalf("proxied data did not reach guacd side: %q %v", buf, err)
	}

	// close: unknown prefix returns silently
	ac.handleProxyClose(map[string]any{"proxyId": "pfwd:1", "connId": connID})
	// error: unknown prefix logs and returns
	ac.handleProxyError(map[string]any{"proxyId": "pfwd:1"})
	// Normal routing of close/error: tear down the guacd-side connection
	g2 := dialRelay(t, addr)
	defer g2.Close()
	connID2, _ := waitForFrame(t, rec.ch, "proxy.new")["connId"].(string)
	ac.handleProxyError(map[string]any{"proxyId": "guac:ac-1", "connId": connID2, "error": "dial refused"})
	expectClosed(t, g2, "routed error")
	g3 := dialRelay(t, addr)
	defer g3.Close()
	connID3, _ := waitForFrame(t, rec.ch, "proxy.new")["connId"].(string)
	ac.handleProxyClose(map[string]any{"proxyId": "guac:ac-1", "connId": connID3, "reason": "target died"})
	expectClosed(t, g3, "routed close")
}

// ---------- GuacRelaySendToAgent (server -> agent frame send path) ----------

// stubPlainConn implements only AgentConn (no SendNotify) -> fails as not
// supporting proxy protocol.
type stubPlainConn struct{}

func (stubPlainConn) SendCommand(string, map[string]any) (map[string]any, error) { return nil, nil }
func (stubPlainConn) SendCommandWithTimeout(string, map[string]any, time.Duration) (map[string]any, error) {
	return nil, nil
}

// stubNotifyConn implements AgentConn + notifySender; records calls and returns err.
type stubNotifyConn struct {
	mu  sync.Mutex
	got map[string]any
	err error
}

func (c *stubNotifyConn) SendCommand(string, map[string]any) (map[string]any, error) { return nil, nil }
func (c *stubNotifyConn) SendCommandWithTimeout(string, map[string]any, time.Duration) (map[string]any, error) {
	return nil, nil
}
func (c *stubNotifyConn) SendNotify(msgType string, data map[string]any) error {
	c.mu.Lock()
	defer c.mu.Unlock()
	m := map[string]any{"type": msgType}
	for k, v := range data {
		m[k] = v
	}
	c.got = m
	return c.err
}

type stubRelayRegistry struct {
	conn AgentConn
	ok   bool
}

func (r *stubRelayRegistry) GetClient(string) (AgentConn, bool) { return r.conn, r.ok }

func TestGuacRelaySendToAgent(t *testing.T) {
	cases := []struct {
		name    string
		reg     NotifyRegistry
		wantErr string
	}{
		{"nil registry", nil, "registry unavailable"},
		{"agent offline", &stubRelayRegistry{conn: nil, ok: false}, "agent agent-x not connected"},
		{"registered nil conn", &stubRelayRegistry{conn: nil, ok: true}, "agent agent-x not connected"},
		{"no notify support", &stubRelayRegistry{conn: stubPlainConn{}, ok: true}, "agent agent-x connection does not support notify push"},
		{"send fails", &stubRelayRegistry{conn: &stubNotifyConn{err: errors.New("link down")}, ok: true}, "link down"},
	}
	for _, tc := range cases {
		err := GuacRelaySendToAgent(tc.reg, "agent-x", "proxy.new", map[string]any{"k": "v"})
		if err == nil || tc.wantErr == "" || err.Error() != tc.wantErr {
			t.Fatalf("%s: got %v, want %q", tc.name, err, tc.wantErr)
		}
	}

	// Happy path: frame type and data are merged and delivered
	sender := &stubNotifyConn{}
	if err := GuacRelaySendToAgent(&stubRelayRegistry{conn: sender, ok: true}, "agent-x", "proxy.data",
		map[string]any{"connId": "c1"}); err != nil {
		t.Fatalf("happy path: %v", err)
	}
	sender.mu.Lock()
	got := sender.got
	sender.mu.Unlock()
	if got["type"] != "proxy.data" || got["connId"] != "c1" {
		t.Fatalf("frame shape: %+v", got)
	}
}

// ---------- SendNotify (exported entry) contract ----------

// recordingConn records frames written out; Read immediately returns EOF (no one reads).
type recordingConn struct {
	mu     sync.Mutex
	frames [][]byte
	closed atomic.Bool
}

func (c *recordingConn) Write(b []byte) (int, error) {
	c.mu.Lock()
	defer c.mu.Unlock()
	cp := make([]byte, len(b))
	copy(cp, b)
	c.frames = append(c.frames, cp)
	return len(b), nil
}
func (c *recordingConn) Read([]byte) (int, error)         { return 0, io.EOF }
func (c *recordingConn) Close() error                     { c.closed.Store(true); return nil }
func (c *recordingConn) LocalAddr() net.Addr              { return nil }
func (c *recordingConn) RemoteAddr() net.Addr             { return nil }
func (c *recordingConn) SetDeadline(time.Time) error      { return nil }
func (c *recordingConn) SetReadDeadline(time.Time) error  { return nil }
func (c *recordingConn) SetWriteDeadline(time.Time) error { return nil }

// SendNotify returns the write failure as-is (the relay uses it to decide
// teardown) and does not close the connection itself — teardown is the
// responsibility of the internal sendNotify wrapper; the semantic layering
// must not be mixed.
func TestSendNotifyExportedSemantics(t *testing.T) {
	rc := &recordingConn{}
	ac := &agentConn{id: "sn-ok", conn: rc, pending: map[uint32]*pendingResponse{}}
	if err := ac.SendNotify("proxy.new", map[string]any{"proxyId": "p1"}); err != nil {
		t.Fatalf("send: %v", err)
	}
	rc.mu.Lock()
	var frame map[string]any
	err := json.Unmarshal(rc.frames[len(rc.frames)-1], &frame)
	rc.mu.Unlock()
	if err != nil || frame["type"] != "proxy.new" || frame["proxyId"] != "p1" {
		t.Fatalf("frame body: %v %v", frame, err)
	}

	c := &shortBlockingConn{block: 500 * time.Millisecond}
	ac2 := &agentConn{id: "sn-fail", conn: c, pending: map[uint32]*pendingResponse{}}
	orig := notifyWriteTimeout
	notifyWriteTimeout = 100 * time.Millisecond
	defer func() { notifyWriteTimeout = orig }()
	if err := ac2.SendNotify("proxy.data", nil); err == nil {
		t.Fatal("write failure must be reported")
	}
	if c.closed.Load() {
		t.Fatal("exported SendNotify must not close the conn; teardown belongs to sendNotify")
	}
}

// ---------- TeamManager.ListTeams (Dashboard list rendering contract) ----------

func TestTeamListTeamsSortedViews(t *testing.T) {
	tm := NewTeamManager()
	if views := tm.ListTeams(); len(views) != 0 {
		t.Fatalf("fresh manager should list no teams, got %d", len(views))
	}
	tm.CreateTeamNamed("alpha", "d1", "leader-a", "agent-a")
	tm.CreateTeamNamed("beta", "d2", "leader-b", "agent-b")

	views := tm.ListTeams()
	if len(views) != 2 {
		t.Fatalf("should list 2 teams, got %d", len(views))
	}
	prev := ""
	for _, v := range views {
		id, _ := v["teamId"].(string)
		if id == "" {
			t.Fatalf("view missing teamId: %+v", v)
		}
		if prev != "" && id < prev {
			t.Fatalf("views must be sorted by teamId ascending: %q after %q", id, prev)
		}
		prev = id
		if v["name"] != "alpha" && v["name"] != "beta" {
			t.Fatalf("unexpected team name: %+v", v)
		}
	}
	if _, err := tm.GetTeamInfo(views[0]["teamId"].(string)); err != nil {
		t.Fatalf("list view id should resolve via GetTeamInfo: %v", err)
	}
}
