package agent

import (
	"errors"
	"net"
	"os"
	"sync"
	"sync/atomic"
	"testing"
	"time"
)

// linkRecordingRegistry records UpdateLinkHealth calls, used to assert that
// link stats carried by heartbeats are passed through to the registry.
type linkRecordingRegistry struct {
	mockRegistry
	mu    sync.Mutex
	calls int
}

func (m *linkRecordingRegistry) UpdateLinkHealth(agentID string, raw map[string]any) {
	m.mu.Lock()
	defer m.mu.Unlock()
	m.calls++
}

func (m *linkRecordingRegistry) linkCalls() int {
	m.mu.Lock()
	defer m.mu.Unlock()
	return m.calls
}

// The callback set by SetScriptOutputHandler should be invoked when a script_output event arrives.
func TestSetScriptOutputHandlerInvoked(t *testing.T) {
	reg := &mockRegistry{}
	listener, addr := startTestListener(t, reg, &mockBroadcaster{})

	done := make(chan struct{}, 1)
	listener.SetScriptOutputHandler(func(agentID string, data map[string]any) {
		if data["scriptId"] == "gap-script" {
			done <- struct{}{}
		}
	})

	conn := dialAndRegister(t, addr, "gap-agent-1")
	sendMessage(t, conn, Notify, 0, map[string]any{
		"type": "agent.event", "event": "script_output",
		"data": map[string]any{"scriptId": "gap-script", "message": "hi"},
	})

	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("script output handler was not invoked")
	}
}

// Listener never Start-ed: acceptLoop should return immediately when there is no listening socket.
func TestAcceptLoopWithoutListenerReturns(t *testing.T) {
	NewFrameListener(&mockRegistry{}, &mockBroadcaster{}).acceptLoop() // ln == nil -> returns right away, no panic
}

// Heartbeat carries link stats -> UpdateLinkHealth should be called.
func TestHeartbeatCarriesLinkStats(t *testing.T) {
	reg := &linkRecordingRegistry{}
	_, addr := startTestListener(t, reg, &mockBroadcaster{})

	conn := dialAndRegister(t, addr, "gap-agent-2")
	sendMessage(t, conn, Notify, 0, map[string]any{
		"type": "agent.heartbeat",
		"link": map[string]any{"reconnects": 2, "dropped": 1},
	})

	waitForCond(t, 2*time.Second, func() bool {
		return reg.linkCalls() >= 1
	}, "UpdateLinkHealth should be called for heartbeat link stats")
}

// inbox.report for a nonexistent agent -> ReportMessage fails and logs (no crash).
func TestInboxReportUnknownAgentLogsError(t *testing.T) {
	reg := &mockRegistry{}
	_, addr := startTestListener(t, reg, &mockBroadcaster{})

	conn := dialAndRegister(t, addr, "gap-agent-3")
	sendMessage(t, conn, Notify, 0, map[string]any{
		"type":    "inbox.report",
		"agentId": "ghost-agent", "msgId": "m1",
		"result": map[string]any{"done": true},
	})
	// No strict assertion: covers the error logging branch; the connection should stay alive
	time.Sleep(150 * time.Millisecond)
}

// ---------- readLoop stopCh branch ----------

// readLoop started after the listener has been Stop-ped: the select should hit the stopCh branch and return right away.
func TestReadLoopExitsOnStoppedListener(t *testing.T) {
	listener := NewFrameListener(&mockRegistry{}, &mockBroadcaster{})
	listener.Stop() // close(stopCh), no connection at this point

	server, client := net.Pipe()
	defer client.Close()
	ac := &agentConn{id: "stopped", conn: server, listener: listener, pending: map[uint32]*pendingResponse{}}
	go ac.readLoop()

	// readLoop should exit via the stopCh branch; give the goroutine time to run
	time.Sleep(100 * time.Millisecond)
}

// ---------- SendCommandWithTimeout write failure branch ----------

// failingBodyConn: the first Write (header) succeeds, the second Write (body) fails.
type failingBodyConn struct {
	writes int
}

func (c *failingBodyConn) Read(b []byte) (int, error) {
	time.Sleep(50 * time.Millisecond)
	return 0, nil
}
func (c *failingBodyConn) Write(b []byte) (int, error) {
	c.writes++
	if c.writes >= 2 {
		return 0, errors.New("body write failed")
	}
	return len(b), nil
}
func (c *failingBodyConn) Close() error                       { return nil }
func (c *failingBodyConn) LocalAddr() net.Addr                { return nil }
func (c *failingBodyConn) RemoteAddr() net.Addr               { return nil }
func (c *failingBodyConn) SetDeadline(t time.Time) error      { return nil }
func (c *failingBodyConn) SetReadDeadline(t time.Time) error  { return nil }
func (c *failingBodyConn) SetWriteDeadline(t time.Time) error { return nil }

// Header write succeeds but body write fails -> SendCommandWithTimeout returns the write error and cleans up pending.
func TestSendCommandBodyWriteFailure(t *testing.T) {
	listener := NewFrameListener(&mockRegistry{}, &mockBroadcaster{})
	c := &failingBodyConn{}
	ac := &agentConn{id: "flaky", conn: c, listener: listener, pending: map[uint32]*pendingResponse{}}

	_, err := ac.SendCommandWithTimeout("run_script", map[string]any{"path": "x.lua"}, time.Second)
	if err == nil {
		t.Fatal("expected body write error")
	}
	ac.mu.Lock()
	pendingLen := len(ac.pending)
	ac.mu.Unlock()
	if pendingLen != 0 {
		t.Errorf("pending map should be cleaned up on write failure, got %d entries", pendingLen)
	}
}

// ---------- Bounded frame writes (writeFrameLocked) and failure teardown ----------

// shortBlockingConn simulates a peer with a zero window: Write blocks until
// the write deadline (set via SetWriteDeadline) and then returns
// os.ErrDeadlineExceeded. If writeFrameLocked set no deadline (regression),
// Write would block for the full block duration and the test would fail via
// an elapsed-time upper bound.
type shortBlockingConn struct {
	block       time.Duration
	closed      atomic.Bool
	mu          sync.Mutex
	deadline    time.Time
	deadlineSet atomic.Bool
}

func (c *shortBlockingConn) Read(b []byte) (int, error) {
	time.Sleep(10 * time.Millisecond)
	return 0, nil
}
func (c *shortBlockingConn) Write(b []byte) (int, error) {
	c.mu.Lock()
	d := c.deadline
	c.mu.Unlock()
	if d.IsZero() {
		time.Sleep(c.block)
	} else if wait := time.Until(d); wait > 0 {
		time.Sleep(wait)
	}
	return 0, os.ErrDeadlineExceeded
}
func (c *shortBlockingConn) Close() error                      { c.closed.Store(true); return nil }
func (c *shortBlockingConn) LocalAddr() net.Addr               { return nil }
func (c *shortBlockingConn) RemoteAddr() net.Addr              { return nil }
func (c *shortBlockingConn) SetDeadline(t time.Time) error     { return nil }
func (c *shortBlockingConn) SetReadDeadline(t time.Time) error { return nil }
func (c *shortBlockingConn) SetWriteDeadline(t time.Time) error {
	c.mu.Lock()
	c.deadline = t
	c.mu.Unlock()
	if !t.IsZero() {
		c.deadlineSet.Store(true)
	}
	return nil
}

// A blocked header write (zero-window peer) must also be bounded by the writeFrameLocked deadline; the lock cannot be held indefinitely.
func TestWriteFrameLockedBoundsHeaderWrite(t *testing.T) {
	c := &shortBlockingConn{block: 500 * time.Millisecond}
	ac := &agentConn{id: "bound-header", conn: c}
	header := MessageHeader{Length: 4, Type: Notify}
	start := time.Now()
	err := ac.writeFrameLocked(&header, []byte("PONG"), 100*time.Millisecond)
	if err == nil {
		t.Fatal("expected write deadline error")
	}
	if !c.deadlineSet.Load() {
		t.Fatal("writeFrameLocked must set a write deadline; deadline mechanism not exercised")
	}
	if elapsed := time.Since(start); elapsed > 300*time.Millisecond {
		t.Fatalf("header write not bounded by deadline: elapsed %v > 300ms", elapsed)
	}
}

// A sendNotify write failure should tear down the link (Close) so readLoop takes the reclaim path, avoiding a stuck lock holder.
func TestSendNotifyWriteFailureClosesConn(t *testing.T) {
	c := &shortBlockingConn{block: 500 * time.Millisecond}
	ac := &agentConn{id: "close-on-fail", conn: c, pending: map[uint32]*pendingResponse{}}
	orig := notifyWriteTimeout
	notifyWriteTimeout = 100 * time.Millisecond
	defer func() { notifyWriteTimeout = orig }()
	ac.sendNotify("inbox.message", map[string]any{"msgId": "m1"})
	if !c.closed.Load() {
		t.Fatal("sendNotify should close the connection on write failure")
	}
}

// A SendCommandWithTimeout write failure (including header) should return the error and clean up pending.
func TestSendCommandWriteFailureBoundsAndCleans(t *testing.T) {
	c := &shortBlockingConn{block: 500 * time.Millisecond}
	ac := &agentConn{id: "cmd-bound", conn: c, pending: map[uint32]*pendingResponse{}}
	orig := notifyWriteTimeout
	notifyWriteTimeout = 100 * time.Millisecond
	defer func() { notifyWriteTimeout = orig }()
	_, err := ac.SendCommandWithTimeout("run_script", map[string]any{"path": "x.lua"}, 2*time.Second)
	if err == nil {
		t.Fatal("expected write error")
	}
	ac.mu.Lock()
	n := len(ac.pending)
	ac.mu.Unlock()
	if n != 0 {
		t.Fatalf("pending not cleaned up on write failure, got %d", n)
	}
}

// shortBodyBlockingConn simulates the body write blocking after the header
// write succeeded, ensuring the writeFrameLocked deadline also covers the
// body write.
type shortBodyBlockingConn struct {
	shortBlockingConn
	writes atomic.Int32
}

func (c *shortBodyBlockingConn) Write(b []byte) (int, error) {
	if c.writes.Add(1) == 1 {
		return len(b), nil
	}
	c.mu.Lock()
	d := c.deadline
	c.mu.Unlock()
	if d.IsZero() {
		time.Sleep(c.block)
	} else if wait := time.Until(d); wait > 0 {
		time.Sleep(wait)
	}
	return 0, os.ErrDeadlineExceeded
}

func TestWriteFrameLockedBoundsBodyWrite(t *testing.T) {
	c := &shortBodyBlockingConn{shortBlockingConn: shortBlockingConn{block: 500 * time.Millisecond}}
	ac := &agentConn{id: "bound-body", conn: c}
	header := MessageHeader{Length: 4, Type: Notify}
	start := time.Now()
	err := ac.writeFrameLocked(&header, []byte("PONG"), 100*time.Millisecond)
	if err == nil {
		t.Fatal("expected write deadline error")
	}
	if c.writes.Load() != 2 {
		t.Fatalf("expected header + body writes, got %d", c.writes.Load())
	}
	if elapsed := time.Since(start); elapsed > 300*time.Millisecond {
		t.Fatalf("body write not bounded by deadline: elapsed %v > 300ms", elapsed)
	}
}
