package integration

import (
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"sync"
	"testing"
	"time"
	"unsafe"
)

// 16-byte message header layout matching internal/agent (native byte order).
const (
	frameHeaderSize = 16
	frameRequest    = byte(1)
	frameResponse   = byte(2)
	frameNotify     = byte(3)
)

var frameEndian = func() binary.ByteOrder {
	var x uint16 = 0x0102
	if *(*byte)(unsafe.Pointer(&x)) == 0x02 {
		return binary.LittleEndian
	}
	return binary.BigEndian
}()

// simCommand records one command dispatched from the orchestrator to an agent.
type simCommand struct {
	Method string
	Seq    uint32
	Data   map[string]any
	At     time.Time
}

// simAgent simulates a C++ runtime: outbound connection to FrameListener speaking the
// same frame protocol. readLoop is the only reader; on Request frames it invokes the
// handler and writes back a Response frame.
type simAgent struct {
	t    *testing.T
	id   string
	conn net.Conn

	wmu      sync.Mutex // guards conn writes (response frames vs test-side notify concurrency)
	mu       sync.Mutex // guards the fields below
	commands []simCommand
	notifies []string
	handler  func(method string, data map[string]any) map[string]any

	// Proxy data plane (Guacamole relay e2e): connID -> target-side connection.
	// Mirrors the runtime ProxyTunnel: proxy.new dials synchronously (ordered; proxy.data
	// frames are serialized by readLoop after the dial, so there is no window where the
	// first packet is lost mid-dial).
	proxyMu    sync.Mutex
	proxyConns map[string]net.Conn
}

// newSimAgent connects to the orchestrator, sends agent.register and waits for register_ack.
func newSimAgent(t *testing.T, addr, agentID, hostname string, handler func(string, map[string]any) map[string]any) *simAgent {
	t.Helper()
	conn, err := net.DialTimeout("tcp", addr, 2*time.Second)
	if err != nil {
		t.Fatalf("sim agent %s dial %s: %v", agentID, addr, err)
	}
	a := &simAgent{t: t, id: agentID, conn: conn, handler: handler,
		proxyConns: map[string]net.Conn{}}
	t.Cleanup(a.close)
	go a.readLoop()

	a.notify("agent.register", map[string]any{
		"agentId":  agentID,
		"hostname": hostname,
	})
	a.waitForNotify(t, "agent.register_ack", 2*time.Second)
	return a
}

func (a *simAgent) close() {
	a.proxyMu.Lock()
	for id, c := range a.proxyConns {
		c.Close()
		delete(a.proxyConns, id)
	}
	a.proxyMu.Unlock()
	a.conn.Close()
}

// ---------- frame read/write ----------

func (a *simAgent) writeFrame(msgType byte, seq uint32, payload any) {
	body, err := json.Marshal(payload)
	if err != nil {
		a.t.Errorf("sim agent %s marshal frame: %v", a.id, err)
		return
	}
	a.wmu.Lock()
	defer a.wmu.Unlock()
	header := make([]byte, frameHeaderSize)
	frameEndian.PutUint32(header[0:4], uint32(len(body)))
	frameEndian.PutUint32(header[4:8], seq)
	header[8] = msgType
	frameEndian.PutUint32(header[12:16], 0)
	if _, err := a.conn.Write(header); err != nil {
		return
	}
	a.conn.Write(body)
}

func (a *simAgent) notify(msgType string, extra map[string]any) {
	payload := map[string]any{"type": msgType}
	for k, v := range extra {
		payload[k] = v
	}
	a.writeFrame(frameNotify, 0, payload)
}

func (a *simAgent) readLoop() {
	for {
		header := make([]byte, frameHeaderSize)
		if _, err := io.ReadFull(a.conn, header); err != nil {
			return
		}
		length := frameEndian.Uint32(header[0:4])
		seq := frameEndian.Uint32(header[4:8])
		msgType := header[8]

		body := make([]byte, length)
		if length > 0 {
			if _, err := io.ReadFull(a.conn, body); err != nil {
				return
			}
		}

		switch msgType {
		case frameRequest:
			a.handleRequest(seq, body)
		case frameNotify:
			a.recordNotify(body)
		}
	}
}

func (a *simAgent) handleRequest(seq uint32, body []byte) {
	var msg map[string]any
	if err := json.Unmarshal(body, &msg); err != nil {
		a.writeFrame(frameResponse, seq, map[string]any{"success": false, "error": "bad request json"})
		return
	}
	method, _ := msg["method"].(string)
	if method == "" {
		method, _ = msg["type"].(string)
	}

	a.mu.Lock()
	a.commands = append(a.commands, simCommand{Method: method, Seq: seq, Data: msg, At: time.Now()})
	handler := a.handler
	a.mu.Unlock()

	resp := map[string]any{"success": true}
	if handler != nil {
		if custom := handler(method, msg); custom != nil {
			resp = custom
		}
	}
	a.writeFrame(frameResponse, seq, resp)
}

func (a *simAgent) recordNotify(body []byte) {
	if string(body) == "PONG" {
		a.mu.Lock()
		a.notifies = append(a.notifies, "PONG")
		a.mu.Unlock()
		return
	}
	var msg map[string]any
	if err := json.Unmarshal(body, &msg); err != nil {
		return
	}
	typ, _ := msg["type"].(string)
	a.mu.Lock()
	a.notifies = append(a.notifies, typ)
	a.mu.Unlock()

	switch typ {
	case "proxy.new": // synchronous dial: readLoop serialization keeps later proxy.data after the dial
		a.proxyHandleNew(msg)
	case "proxy.data":
		a.proxyDeliver(msg)
	case "proxy.close":
		a.proxyDrop(msg)
	}
}

// ---------- proxy data plane (Guacamole target forwarding e2e, mirrors runtime ProxyTunnel) ----------

func (a *simAgent) proxyHandleNew(msg map[string]any) {
	proxyID, _ := msg["proxyId"].(string)
	connID, _ := msg["connId"].(string)
	target, _ := msg["target"].(string)
	conn, err := net.DialTimeout("tcp", target, 2*time.Second)
	if err != nil {
		a.notify("proxy.error", map[string]any{
			"proxyId": proxyID, "connId": connID, "error": err.Error(),
		})
		return
	}
	a.proxyMu.Lock()
	a.proxyConns[connID] = conn
	a.proxyMu.Unlock()

	go func() { // target -> server read pump
		buf := make([]byte, 32*1024)
		for {
			n, err := conn.Read(buf)
			if n > 0 {
				a.notify("proxy.data", map[string]any{
					"proxyId": proxyID,
					"connId":  connID,
					"data":    base64.StdEncoding.EncodeToString(buf[:n]),
				})
			}
			if err != nil {
				if a.proxyRemove(connID) {
					a.notify("proxy.close", map[string]any{
						"proxyId": proxyID, "connId": connID, "reason": err.Error(),
					})
				}
				return
			}
		}
	}()
}

func (a *simAgent) proxyDeliver(msg map[string]any) {
	connID, _ := msg["connId"].(string)
	dataB64, _ := msg["data"].(string)
	data, err := base64.StdEncoding.DecodeString(dataB64)
	if err != nil {
		return
	}
	a.proxyMu.Lock()
	conn := a.proxyConns[connID]
	a.proxyMu.Unlock()
	if conn != nil {
		_, _ = conn.Write(data)
	}
}

func (a *simAgent) proxyDrop(msg map[string]any) {
	connID, _ := msg["connId"].(string)
	a.proxyRemove(connID)
}

// proxyRemove removes and closes one target connection (idempotent; returns whether this call removed it).
func (a *simAgent) proxyRemove(connID string) bool {
	a.proxyMu.Lock()
	conn, ok := a.proxyConns[connID]
	if ok {
		delete(a.proxyConns, connID)
	}
	a.proxyMu.Unlock()
	if ok {
		conn.Close()
	}
	return ok
}

// ---------- agent-initiated behavior ----------

// heartbeat reports a heartbeat (agent.heartbeat Notify); status/resources semantics match the runtime.
func (a *simAgent) heartbeat(status string, resources map[string]any) {
	extra := map[string]any{"status": status}
	if resources != nil {
		extra["resources"] = resources
	}
	a.notify("agent.heartbeat", extra)
}

// pushEvent reports an agent event (agent.event Notify), e.g. script_output.
func (a *simAgent) pushEvent(event string, data map[string]any) {
	a.notify("agent.event", map[string]any{"event": event, "data": data})
}

// ping sends a 4-byte PING keepalive frame; the server should reply PONG and refresh the heartbeat.
func (a *simAgent) ping() {
	a.wmu.Lock()
	defer a.wmu.Unlock()
	header := make([]byte, frameHeaderSize)
	frameEndian.PutUint32(header[0:4], 4)
	header[8] = frameNotify
	if _, err := a.conn.Write(header); err != nil {
		return
	}
	a.conn.Write([]byte("PING"))
}

// ---------- assertion helpers ----------

func (a *simAgent) setHandler(h func(method string, data map[string]any) map[string]any) {
	a.mu.Lock()
	defer a.mu.Unlock()
	a.handler = h
}

func (a *simAgent) commandsOf(method string) []simCommand {
	a.mu.Lock()
	defer a.mu.Unlock()
	var out []simCommand
	for _, c := range a.commands {
		if c.Method == method {
			out = append(out, c)
		}
	}
	return out
}

func (a *simAgent) waitForCommands(t *testing.T, method string, n int, timeout time.Duration) []simCommand {
	t.Helper()
	var out []simCommand
	waitUntil(t, timeout, fmt.Sprintf("agent %s received %d %s command(s)", a.id, n, method), func() bool {
		out = a.commandsOf(method)
		return len(out) >= n
	})
	return out
}

func (a *simAgent) waitForNotify(t *testing.T, typ string, timeout time.Duration) {
	t.Helper()
	waitUntil(t, timeout, fmt.Sprintf("agent %s received %s notify", a.id, typ), func() bool {
		a.mu.Lock()
		defer a.mu.Unlock()
		for _, got := range a.notifies {
			if got == typ {
				return true
			}
		}
		return false
	})
}
