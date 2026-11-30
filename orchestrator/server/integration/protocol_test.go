package integration

// Cross-language frame/protocol integration tests.
//
// Verify byte-level compatibility between the Go FrameListener and the C++ runtime
// (libs/transport session.hpp's Message::serialize() = MessageHeader memcpy + body):
//
//	C++ MessageHeader (session.hpp:47, 16 bytes, memcpy on little-endian platforms):
//	  uint32_t length;      // [0:4]   body length
//	  uint32_t sequence;    // [4:8]   sequence number
//	  MessageType type;     // [8]     1=Request 2=Response 3=Notify 4=Error
//	  (padding)             // [9:12]  3-byte alignment padding
//	  uint32_t reserved;    // [12:16] reserved
//
// The Go-side mirror definitions live in internal/agent/client.go. The four frame types map
// to the architecture doc's command flows: agent.register / agent.heartbeat / command dispatch
// (Request+Response, i.e. the wire form of command.run_script -> command.result) / event
// report (agent.event).
//
// All tests go through raw TCP byte read/write (not the simAgent high-level wrapper), so what
// is verified is the serialized bytes themselves, not shared code paths on both Go sides.

import (
	"encoding/json"
	"io"
	"net"
	"testing"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
)

// Aligns with the C++ MessageType enum (session.hpp:40).
const (
	cppRequest  = byte(1)
	cppResponse = byte(2)
	cppNotify   = byte(3)
	cppError    = byte(4)
)

// maxFrameBody matches internal/agent's maxResponseSize (16 MiB).
const maxFrameBody = 16 * 1024 * 1024

// dialProtocol opens a raw connection to the FrameListener (simulating C++ runtime outbound).
func dialProtocol(t *testing.T, env *testEnv) net.Conn {
	t.Helper()
	conn, err := net.DialTimeout("tcp", env.agentAddr, 2*time.Second)
	if err != nil {
		t.Fatalf("dial frame listener: %v", err)
	}
	t.Cleanup(func() { conn.Close() })
	return conn
}

// writeCppFrame writes one frame following C++ Message::serialize()'s byte layout.
func writeCppFrame(t *testing.T, conn net.Conn, msgType byte, seq uint32, body []byte) {
	t.Helper()
	header := make([]byte, 16)
	frameEndian.PutUint32(header[0:4], uint32(len(body)))
	frameEndian.PutUint32(header[4:8], seq)
	header[8] = msgType
	frameEndian.PutUint32(header[12:16], 0) // reserved
	if _, err := conn.Write(header); err != nil {
		t.Fatalf("write frame header: %v", err)
	}
	if len(body) > 0 {
		if _, err := conn.Write(body); err != nil {
			t.Fatalf("write frame body: %v", err)
		}
	}
}

// writeCppJSONFrame writes a frame with a JSON body.
func writeCppJSONFrame(t *testing.T, conn net.Conn, msgType byte, seq uint32, payload any) {
	t.Helper()
	body, err := json.Marshal(payload)
	if err != nil {
		t.Fatalf("marshal frame body: %v", err)
	}
	writeCppFrame(t, conn, msgType, seq, body)
}

// readCppFrame reads one frame from the C++ Message::deserialize() viewpoint, returning the raw header bytes and body.
func readCppFrame(t *testing.T, conn net.Conn, timeout time.Duration) (header []byte, msgType byte, seq uint32, body []byte) {
	t.Helper()
	if err := conn.SetReadDeadline(time.Now().Add(timeout)); err != nil {
		t.Fatalf("set read deadline: %v", err)
	}
	header = make([]byte, 16)
	if _, err := io.ReadFull(conn, header); err != nil {
		t.Fatalf("read frame header: %v", err)
	}
	length := frameEndian.Uint32(header[0:4])
	seq = frameEndian.Uint32(header[4:8])
	msgType = header[8]
	if length > 0 {
		body = make([]byte, length)
		if _, err := io.ReadFull(conn, body); err != nil {
			t.Fatalf("read frame body (%d bytes): %v", length, err)
		}
	}
	return header, msgType, seq, body
}

// assertHeaderLayout asserts the header bytes strictly match the C++ MessageHeader layout.
func assertHeaderLayout(t *testing.T, header []byte, wantType byte, wantSeq uint32, bodyLen int) {
	t.Helper()
	if got := frameEndian.Uint32(header[0:4]); got != uint32(bodyLen) {
		t.Errorf("header.length = %d, want %d", got, bodyLen)
	}
	if got := frameEndian.Uint32(header[4:8]); got != wantSeq {
		t.Errorf("header.sequence = %d, want %d", got, wantSeq)
	}
	if header[8] != wantType {
		t.Errorf("header.type = %d, want %d", header[8], wantType)
	}
	if got := frameEndian.Uint32(header[12:16]); got != 0 {
		t.Errorf("header.reserved = %d, want 0", got)
	}
}

// registerRawAgent performs agent.register with raw bytes and returns the register_ack body.
func registerRawAgent(t *testing.T, conn net.Conn, agentID, hostname string) map[string]any {
	t.Helper()
	writeCppJSONFrame(t, conn, cppNotify, 0, map[string]any{
		"type":     "agent.register",
		"agentId":  agentID,
		"hostname": hostname,
	})
	_, msgType, _, body := readCppFrame(t, conn, 3*time.Second)
	if msgType != cppNotify {
		t.Fatalf("register_ack frame type = %d, want Notify(3)", msgType)
	}
	var ack map[string]any
	if err := json.Unmarshal(body, &ack); err != nil {
		t.Fatalf("register_ack body not json: %v", err)
	}
	if ack["type"] != "agent.register_ack" {
		t.Fatalf("register_ack type = %v, want agent.register_ack", ack["type"])
	}
	return ack
}

// waitRegistry waits until the agent in the registry satisfies cond.
func waitRegistry(t *testing.T, env *testEnv, agentID string, cond func(*agent.AgentInfo) bool, desc string) *agent.AgentInfo {
	t.Helper()
	var info *agent.AgentInfo
	waitUntil(t, 3*time.Second, desc, func() bool {
		got, ok := env.registry.Get(agentID)
		if !ok {
			return false
		}
		if cond(got) {
			info = got
			return true
		}
		return false
	})
	return info
}

// ---------- 1. agent.register ----------

// Byte-level verification of agent.register: a C++-layout Notify frame in, a register_ack
// Notify frame out, successful registration in the registry, and a response header layout
// parseable by C++ Message::deserialize().
func TestProtocolAgentRegisterRoundTrip(t *testing.T) {
	env := newTestEnv(t)
	conn := dialProtocol(t, env)

	ack := registerRawAgent(t, conn, "proto-register-1", "cpp-host")
	if ack["agentId"] != "proto-register-1" {
		t.Errorf("register_ack agentId = %v, want proto-register-1", ack["agentId"])
	}

	info := waitRegistry(t, env, "proto-register-1",
		func(i *agent.AgentInfo) bool { return i.Status == agent.StatusOnline },
		"agent online after register")
	if info.Hostname != "cpp-host" {
		t.Errorf("registry hostname = %q, want cpp-host", info.Hostname)
	}
}

// ---------- 2. agent.heartbeat ----------

// The heartbeat frame updates registry status/resources/link stats; the PING keepalive frame gets a PONG and refreshes the heartbeat time.
func TestProtocolAgentHeartbeatUpdatesRegistry(t *testing.T) {
	env := newTestEnv(t)
	conn := dialProtocol(t, env)
	registerRawAgent(t, conn, "proto-heartbeat-1", "cpp-host")

	// Heartbeat fields matching remote_client.cpp: status/resources/link
	// (resources nested per agent.ResourceStats: cpu/memory/disk/network/system)
	writeCppJSONFrame(t, conn, cppNotify, 0, map[string]any{
		"type":   "agent.heartbeat",
		"status": "online",
		"resources": map[string]any{
			"cpu":    map[string]any{"usage": 42.5, "cores": 8, "model": "i7"},
			"memory": map[string]any{"total": 16000000000, "available": 8000000000, "usage": 61.0},
		},
		"link": map[string]any{
			"reconnects":           3,
			"dropped":              1,
			"outboxPending":        2,
			"lastDisconnectReason": "connection_reset",
			"sessionUptimeMs":      95000,
		},
	})

	info := waitRegistry(t, env, "proto-heartbeat-1",
		func(i *agent.AgentInfo) bool {
			return i.Resources.CPU.Usage == 42.5 && i.Resources.Memory.Usage == 61.0 && i.Link.Reconnects == 3
		},
		"heartbeat wrote resources and link stats")
	if info.Resources.CPU.Cores != 8 || info.Resources.CPU.Model != "i7" {
		t.Errorf("cpu stats = %+v, want cores=8 model=i7", info.Resources.CPU)
	}
	if info.Link.Dropped != 1 || info.Link.OutboxPending != 2 {
		t.Errorf("link stats = %+v, want dropped=1 outboxPending=2", info.Link)
	}
	if info.Link.LastDisconnectReason != "connection_reset" || info.Link.SessionUptimeMs != 95000 {
		t.Errorf("link stats = %+v, want reason=connection_reset uptime=95000", info.Link)
	}

	// PING keepalive frame (Notify + 4-byte "PING") -> should reply PONG
	writeCppFrame(t, conn, cppNotify, 0, []byte("PING"))
	header, msgType, _, body := readCppFrame(t, conn, 3*time.Second)
	if msgType != cppNotify || string(body) != "PONG" {
		t.Fatalf("PING reply = type %d body %q, want Notify(3) PONG", msgType, body)
	}
	assertHeaderLayout(t, header, cppNotify, 0, 4)
}

// ---------- 3. command dispatch / result (Request + Response) ----------

// The server dispatches a command: wire layout is a Request frame (paired by sequence); after
// the runtime replies with a Response frame, SendCommand resolves the result -- the wire form
// of the architecture doc's command.run_script -> command.result.
func TestProtocolCommandDispatchResult(t *testing.T) {
	env := newTestEnv(t)
	conn := dialProtocol(t, env)
	registerRawAgent(t, conn, "proto-command-1", "cpp-host")

	// Server side dispatches the command asynchronously (SendCommandWithTimeout blocks waiting for the Response)
	type result struct {
		resp map[string]any
		err  error
	}
	cmdCh := make(chan result, 1)
	go func() {
		client, ok := env.registry.GetClient("proto-command-1")
		if !ok {
			cmdCh <- result{err: io.ErrUnexpectedEOF}
			return
		}
		resp, err := client.SendCommandWithTimeout("command.run_script", map[string]any{
			"command_id": "cmd-42",
			"script":     "demo.lua",
		}, 5*time.Second)
		cmdCh <- result{resp: resp, err: err}
	}()

	// Read the command frame from the C++ viewpoint: type=Request(1), sequence, body carries the method
	header, msgType, seq, body := readCppFrame(t, conn, 3*time.Second)
	if msgType != cppRequest {
		t.Fatalf("command frame type = %d, want Request(1)", msgType)
	}
	var req map[string]any
	if err := json.Unmarshal(body, &req); err != nil {
		t.Fatalf("command body not json: %v", err)
	}
	if req["method"] != "command.run_script" {
		t.Errorf("command method = %v, want command.run_script", req["method"])
	}
	if req["command_id"] != "cmd-42" {
		t.Errorf("command_id = %v, want cmd-42", req["command_id"])
	}
	assertHeaderLayout(t, header, cppRequest, seq, len(body))

	// The runtime replies with a Response frame (same sequence) -- command.result
	writeCppJSONFrame(t, conn, cppResponse, seq, map[string]any{
		"command_id": "cmd-42",
		"success":    true,
		"data":       map[string]any{"exitCode": 0},
	})

	select {
	case got := <-cmdCh:
		if got.err != nil {
			t.Fatalf("SendCommand error: %v", got.err)
		}
		if got.resp["success"] != true {
			t.Errorf("command result = %v, want success", got.resp)
		}
		data, _ := got.resp["data"].(map[string]any)
		if data == nil || data["exitCode"] != float64(0) {
			t.Errorf("command result data = %v, want exitCode=0", got.resp["data"])
		}
	case <-time.After(5 * time.Second):
		t.Fatal("SendCommand did not return after runtime response")
	}
}

// ---------- 4. event report (agent.event) ----------

// The runtime reports an event frame (agent.event/script_output): the server parses it and
// persists it to ExecutionLog via ScriptOutputHandler (dashboard receives the broadcast over WebSocket).
func TestProtocolEventReportPersisted(t *testing.T) {
	env := newTestEnv(t)
	conn := dialProtocol(t, env)
	registerRawAgent(t, conn, "proto-event-1", "cpp-host")

	writeCppJSONFrame(t, conn, cppNotify, 0, map[string]any{
		"type":  "agent.event",
		"event": "script_output",
		"data": map[string]any{
			"scriptId": "proto-event-script",
			"message":  "hello from cpp runtime",
			"level":    "warn",
		},
	})

	waitUntil(t, 3*time.Second, "script_output event persisted", func() bool {
		var logs []models.ExecutionLog
		env.db.Where("script_id = ?", "proto-event-script").Find(&logs)
		return len(logs) == 1 && logs[0].Output == "hello from cpp runtime" && logs[0].Level == "warn"
	})
}

// ---------- 5. Edge: oversized payload ----------

// A header.length above the 16 MiB cap: the server must drop the connection (no giant buffer
// allocation), and the listener must stay alive and accept new connections.
func TestProtocolOversizedPayloadRejected(t *testing.T) {
	env := newTestEnv(t)

	conn, err := net.DialTimeout("tcp", env.agentAddr, 2*time.Second)
	if err != nil {
		t.Fatalf("dial: %v", err)
	}
	header := make([]byte, 16)
	frameEndian.PutUint32(header[0:4], maxFrameBody+1)
	header[8] = cppNotify
	if _, err := conn.Write(header); err != nil {
		t.Fatalf("write oversized header: %v", err)
	}

	// The server should close the connection (read hits EOF); set a read deadline to avoid hanging
	conn.SetReadDeadline(time.Now().Add(3 * time.Second))
	if _, err := conn.Read(make([]byte, 16)); err == nil {
		t.Fatal("expected connection close after oversized frame header")
	} else if err != io.EOF {
		// A TCP RST also counts as a disconnect
		t.Logf("connection terminated with: %v", err)
	}
	conn.Close()

	// The listener should still be healthy: new connections can register normally
	refresh := dialProtocol(t, env)
	registerRawAgent(t, refresh, "proto-oversize-recover", "cpp-host")
}

// ---------- 6. Edge: malformed frames ----------

// Three classes of malformed input must not crash the listener:
// a) Notify body with invalid JSON -> log and skip, connection stays usable
// b) Unknown MessageType (e.g. 200) -> log and skip, connection stays usable
// c) Truncated header (disconnect after 8 bytes) -> connection closed, no panic
func TestProtocolMalformedFramesTolerated(t *testing.T) {
	env := newTestEnv(t)
	conn := dialProtocol(t, env)

	// a) Notify with a non-JSON body
	writeCppFrame(t, conn, cppNotify, 0, []byte("not-json{{"))

	// b) Unknown message type
	writeCppJSONFrame(t, conn, byte(200), 0, map[string]any{"type": "whatever"})

	// c) The Error type (enum defined but no handler branch) should also just be skipped
	writeCppJSONFrame(t, conn, cppError, 0, map[string]any{"type": "err"})

	// The connection should still be usable: a subsequent valid register succeeds
	ack := registerRawAgent(t, conn, "proto-malformed-1", "cpp-host")
	if ack["agentId"] != "proto-malformed-1" {
		t.Fatalf("connection unusable after malformed frames: %v", ack)
	}

	// Truncated header: write 8 bytes then close -> the server fails reading the header and disconnects, no panic
	trunc, err := net.DialTimeout("tcp", env.agentAddr, 2*time.Second)
	if err != nil {
		t.Fatalf("dial truncated-header conn: %v", err)
	}
	trunc.Write([]byte{0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07})
	trunc.Close()

	// Listener alive
	after := dialProtocol(t, env)
	registerRawAgent(t, after, "proto-malformed-2", "cpp-host")
}

// ---------- 7. Edge: disconnect/reconnect ----------

// After the runtime disconnects the server should mark the agent offline; after reconnecting
// and re-registering, the registry returns to online and the command channel works again
// (C++ RemoteClient reconnect semantics).
func TestProtocolReconnectAfterDisconnect(t *testing.T) {
	env := newTestEnv(t)

	conn1, err := net.DialTimeout("tcp", env.agentAddr, 2*time.Second)
	if err != nil {
		t.Fatalf("dial: %v", err)
	}
	registerRawAgent(t, conn1, "proto-reconnect-1", "cpp-host")
	waitRegistry(t, env, "proto-reconnect-1",
		func(i *agent.AgentInfo) bool { return i.Status == agent.StatusOnline },
		"online after first register")

	// Disconnect -> server Unregister -> offline (entry kept, status flipped)
	conn1.Close()
	waitRegistry(t, env, "proto-reconnect-1",
		func(i *agent.AgentInfo) bool { return i.Status == agent.StatusOffline },
		"offline after disconnect")

	// Reconnect -> register -> back online, command channel usable again
	conn2 := dialProtocol(t, env)
	registerRawAgent(t, conn2, "proto-reconnect-1", "cpp-host")
	waitRegistry(t, env, "proto-reconnect-1",
		func(i *agent.AgentInfo) bool { return i.Status == agent.StatusOnline },
		"online again after re-register")

	cmdDone := make(chan error, 1)
	go func() {
		client, ok := env.registry.GetClient("proto-reconnect-1")
		if !ok {
			cmdDone <- io.ErrUnexpectedEOF
			return
		}
		_, err := client.SendCommandWithTimeout("get_status", nil, 3*time.Second)
		cmdDone <- err
	}()

	// Receiving a Request frame proves the post-reconnect command channel works; reply with a Response to complete the round trip
	_, msgType, seq, _ := readCppFrame(t, conn2, 3*time.Second)
	if msgType != cppRequest {
		t.Fatalf("post-reconnect frame type = %d, want Request(1)", msgType)
	}
	writeCppJSONFrame(t, conn2, cppResponse, seq, map[string]any{"success": true})
	if err := <-cmdDone; err != nil {
		t.Fatalf("post-reconnect command failed: %v", err)
	}
}
