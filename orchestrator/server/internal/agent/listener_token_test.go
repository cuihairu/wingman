package agent

import (
	"encoding/json"
	"net"
	"testing"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
)

// startTestListenerWithTokens starts a test listener with the token whitelist enabled.
func startTestListenerWithTokens(t *testing.T, tokens ...string) (string, *recordingRegistry) {
	t.Helper()
	reg := newRecordingRegistry()
	broadcast := &mockBroadcaster{}
	l, addr := startTestListener(t, reg, broadcast)
	l.SetAgentTokens(tokens)
	return addr, reg
}

// dialAndRegisterToken connects and sends a registration with or without a token; returns the ack payload and connection.
func dialAndRegisterToken(t *testing.T, addr, agentID string, token string, withToken bool) (map[string]any, net.Conn) {
	t.Helper()
	conn, err := net.Dial("tcp", addr)
	if err != nil {
		t.Fatalf("dial: %v", err)
	}
	t.Cleanup(func() { conn.Close() })

	msg := map[string]any{
		"type": "agent.register", "agentId": agentID, "hostname": "tk-host",
	}
	if withToken {
		msg["token"] = token
	}
	sendMessage(t, conn, Notify, 0, msg)

	conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	ack := readFrame(t, conn)
	var payload map[string]any
	if err := json.Unmarshal(ack.body, &payload); err != nil {
		t.Fatalf("register ack body: %v", err)
	}
	if payload["type"] != "agent.register_ack" {
		t.Fatalf("expected register_ack, got %v", payload["type"])
	}
	return payload, conn
}

// readFrameE reads one frame but returns errors to the caller (used for disconnect detection; readFrame Fatals instead).
func readFrameE(conn net.Conn) (frame, error) {
	header, err := readN(conn, messageHeaderSize)
	if err != nil {
		return frame{}, err
	}
	f := frame{
		msgType:  MessageType(header[8]),
		sequence: testEndian.Uint32(header[4:8]),
	}
	length := testEndian.Uint32(header[0:4])
	if length > 0 {
		body, err := readN(conn, int(length))
		if err != nil {
			return f, err
		}
		f.body = body
	}
	return f, nil
}

// registeredWith checks whether the given agent is registered in a recordingRegistry.
func registeredWith(reg *recordingRegistry, agentID string) bool {
	registered, _, _, _ := reg.snapshot()
	for _, id := range registered {
		if id == agentID {
			return true
		}
	}
	return false
}

// TestRegisterTokenAuthAccepted: registration with the correct token succeeds.
func TestRegisterTokenAuthAccepted(t *testing.T) {
	addr, reg := startTestListenerWithTokens(t, "secret-a", "secret-b")

	payload, conn := dialAndRegisterToken(t, addr, "tk-ok", "secret-b", true)
	if payload["success"] != true {
		t.Fatalf("expected success ack, got %v", payload)
	}
	waitForCond(t, time.Second, func() bool { return registeredWith(reg, "tk-ok") }, "tk-ok registered")
	_ = conn
}

// TestRegisterTokenAuthRejected: wrong token -> ack success:false + not
// registered + the server closes the connection.
func TestRegisterTokenAuthRejected(t *testing.T) {
	addr, reg := startTestListenerWithTokens(t, "secret-a")

	payload, conn := dialAndRegisterToken(t, addr, "tk-bad", "wrong-token", true)
	if payload["success"] != false {
		t.Fatalf("expected failure ack, got %v", payload)
	}
	if msg, _ := payload["error"].(string); msg == "" {
		t.Errorf("failure ack should carry error text, got %v", payload)
	}

	time.Sleep(100 * time.Millisecond)
	if registeredWith(reg, "tk-bad") {
		t.Errorf("rejected agent must not be registered")
	}

	// The server should disconnect right after the ack
	conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	if _, err := readFrameE(conn); err == nil {
		t.Errorf("server should close connection after rejection")
	}
}

// TestRegisterTokenAuthMissing: auth enabled but no token supplied -> also rejected.
func TestRegisterTokenAuthMissing(t *testing.T) {
	addr, reg := startTestListenerWithTokens(t, "secret-a")

	payload, conn := dialAndRegisterToken(t, addr, "tk-none", "", false)
	if payload["success"] != false {
		t.Fatalf("expected failure ack for missing token, got %v", payload)
	}
	time.Sleep(100 * time.Millisecond)
	if registeredWith(reg, "tk-none") {
		t.Errorf("agent without token must not be registered")
	}
	_ = conn
}

// TestRegisterTokenAuthDisabled: auth disabled (default) -> fully compatible with token-less registration.
func TestRegisterTokenAuthDisabled(t *testing.T) {
	addr, reg := startTestListenerWithTokens(t) // empty -> no auth

	payload, conn := dialAndRegisterToken(t, addr, "tk-legacy", "", false)
	if payload["success"] != true {
		t.Fatalf("auth disabled should accept token-less register, got %v", payload)
	}
	waitForCond(t, time.Second, func() bool { return registeredWith(reg, "tk-legacy") }, "tk-legacy registered")
	_ = conn
}

// startTestListenerWithStore starts a test listener with the per-agent token DB source enabled.
func startTestListenerWithStore(t *testing.T, store *TokenStore) (string, *recordingRegistry) {
	t.Helper()
	reg := newRecordingRegistry()
	broadcast := &mockBroadcaster{}
	l, addr := startTestListener(t, reg, broadcast)
	l.SetTokenStore(store)
	return addr, reg
}

// TestRegisterDBTokenAccepted: a DB-sourced token verifies and registration proceeds.
func TestRegisterDBTokenAccepted(t *testing.T) {
	store := NewTokenStore(newTokenTestDB(t))
	plain := mustCreateToken(t, store, "pixel-8", "")

	addr, reg := startTestListenerWithStore(t, store)
	payload, conn := dialAndRegisterToken(t, addr, "tk-db", plain, true)
	if payload["success"] != true {
		t.Fatalf("DB token should be accepted, got %v", payload)
	}
	waitForCond(t, time.Second, func() bool { return registeredWith(reg, "tk-db") }, "tk-db registered")
	_ = conn
}

// TestRegisterDBTokenRejectedWhenRevoked: a revoked DB token is rejected and the connection is closed.
func TestRegisterDBTokenRejectedWhenRevoked(t *testing.T) {
	store := NewTokenStore(newTokenTestDB(t))
	plain := mustCreateToken(t, store, "pixel-8", "")
	if _, err := store.Revoke(1); err != nil {
		t.Fatalf("revoke: %v", err)
	}

	addr, reg := startTestListenerWithStore(t, store)
	payload, conn := dialAndRegisterToken(t, addr, "tk-revoked", plain, true)
	if payload["success"] != false {
		t.Fatalf("revoked token should be rejected, got %v", payload)
	}
	time.Sleep(100 * time.Millisecond)
	if registeredWith(reg, "tk-revoked") {
		t.Errorf("revoked-token agent must not be registered")
	}
	conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	if _, err := readFrameE(conn); err == nil {
		t.Errorf("server should close connection after DB-token rejection")
	}
}

// TestRegisterStoreOnlyModeRejectsMissingToken: empty env whitelist + DB
// source enabled = DB-only control-plane mode; token-less registration is
// rejected (authRequired overrides the DB source).
func TestRegisterStoreOnlyModeRejectsMissingToken(t *testing.T) {
	store := NewTokenStore(newTokenTestDB(t))
	mustCreateToken(t, store, "any", "")

	addr, reg := startTestListenerWithStore(t, store)
	payload, conn := dialAndRegisterToken(t, addr, "tk-none", "", false)
	if payload["success"] != false {
		t.Fatalf("store-only mode should reject token-less register, got %v", payload)
	}
	time.Sleep(100 * time.Millisecond)
	if registeredWith(reg, "tk-none") {
		t.Errorf("token-less agent must not be registered in store-only mode")
	}
	_ = conn
}

// TestRegisterEnvAndDBTokensBothAccepted: both sources coexist; env hits and DB hits are both allowed.
func TestRegisterEnvAndDBTokensBothAccepted(t *testing.T) {
	store := NewTokenStore(newTokenTestDB(t))
	dbPlain := mustCreateToken(t, store, "migrated", "")

	reg := newRecordingRegistry()
	broadcast := &mockBroadcaster{}
	l, addr := startTestListener(t, reg, broadcast)
	l.SetAgentTokens([]string{"env-token"})
	l.SetTokenStore(store)

	payload, conn := dialAndRegisterToken(t, addr, "tk-env", "env-token", true)
	if payload["success"] != true {
		t.Fatalf("env token should still be accepted, got %v", payload)
	}
	waitForCond(t, time.Second, func() bool { return registeredWith(reg, "tk-env") }, "tk-env registered")

	payload, conn2 := dialAndRegisterToken(t, addr, "tk-db2", dbPlain, true)
	if payload["success"] != true {
		t.Fatalf("DB token should be accepted alongside env, got %v", payload)
	}
	waitForCond(t, time.Second, func() bool { return registeredWith(reg, "tk-db2") }, "tk-db2 registered")
	_ = conn
	_ = conn2
}

// TestRegisterBoundTokenWrongAgentRejected: bound tokens verify agentId;
// a valid token with a mismatched agentId -> rejected.
func TestRegisterBoundTokenWrongAgentRejected(t *testing.T) {
	store := NewTokenStore(newTokenTestDB(t))
	plain := mustCreateToken(t, store, "pixel-8", "agent-pixel-8")

	addr, reg := startTestListenerWithStore(t, store)
	payload, conn := dialAndRegisterToken(t, addr, "agent-other", plain, true)
	if payload["success"] != false {
		t.Fatalf("bound token with wrong agentId should be rejected, got %v", payload)
	}
	time.Sleep(100 * time.Millisecond)
	if registeredWith(reg, "agent-other") {
		t.Errorf("agent beyond binding must not be registered")
	}
	_ = conn
}

// TestRegisterEmptyStoreKeepsAuthClosed: DB source attached but no valid
// tokens and env empty -> auth stays closed (backward compatibility unchanged).
func TestRegisterEmptyStoreKeepsAuthClosed(t *testing.T) {
	store := NewTokenStore(newTokenTestDB(t)) // zero tokens

	addr, reg := startTestListenerWithStore(t, store)
	payload, conn := dialAndRegisterToken(t, addr, "tk-open", "", false)
	if payload["success"] != true {
		t.Fatalf("empty env + empty DB should keep auth closed, got %v", payload)
	}
	waitForCond(t, time.Second, func() bool { return registeredWith(reg, "tk-open") }, "tk-open registered")
	_ = conn
}

// ---- challenge-response (section 6.1) ----

// dialRegisterChallenge sends a challenge-style registration (no plaintext
// token), reads the server's auth.challenge Request, and returns the
// connection, request sequence, and nonce.
func dialRegisterChallenge(t *testing.T, addr, agentID string) (net.Conn, uint32, string) {
	t.Helper()
	conn, err := net.Dial("tcp", addr)
	if err != nil {
		t.Fatalf("dial: %v", err)
	}
	t.Cleanup(func() { conn.Close() })

	sendMessage(t, conn, Notify, 0, map[string]any{
		"type": "agent.register", "agentId": agentID, "hostname": "ch-host",
		"challenge": true,
	})

	conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	f, err := readFrameE(conn)
	if err != nil {
		t.Fatalf("read challenge request: %v", err)
	}
	if f.msgType != Request {
		t.Fatalf("expected Request frame for auth.challenge, got %v", f.msgType)
	}
	var payload map[string]any
	if err := json.Unmarshal(f.body, &payload); err != nil {
		t.Fatalf("challenge body: %v", err)
	}
	if payload["type"] != "auth.challenge" {
		t.Fatalf("expected auth.challenge, got %v", payload["type"])
	}
	nonce, _ := payload["nonce"].(string)
	if len(nonce) != 64 { // 32 bytes as hex
		t.Fatalf("nonce should be 64 hex chars (32 bytes), got %d: %q", len(nonce), nonce)
	}
	return conn, f.sequence, nonce
}

// answerChallenge answers a challenge with a correct or wrong HMAC (Response frame echoing the sequence).
func answerChallenge(t *testing.T, conn net.Conn, seq uint32, macHex string) {
	t.Helper()
	sendMessage(t, conn, Response, seq, map[string]any{"hmac": macHex})
}

// readRegisterAck reads the next frame, asserts it is register_ack, and returns its payload.
func readRegisterAck(t *testing.T, conn net.Conn) map[string]any {
	t.Helper()
	conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	f, err := readFrameE(conn)
	if err != nil {
		t.Fatalf("read register ack: %v", err)
	}
	var payload map[string]any
	if err := json.Unmarshal(f.body, &payload); err != nil {
		t.Fatalf("ack body: %v", err)
	}
	if payload["type"] != "agent.register_ack" {
		t.Fatalf("expected register_ack, got %v", payload["type"])
	}
	return payload
}

// TestRegisterChallengeEnvTokenAccepted: challenge response with an env
// whitelist token passes; the plaintext token never crosses the wire and the
// server verifies with sha256hex(token) as the HMAC key.
func TestRegisterChallengeEnvTokenAccepted(t *testing.T) {
	addr, reg := startTestListenerWithTokens(t, "env-secret")

	conn, seq, nonce := dialRegisterChallenge(t, addr, "tk-ch-env")
	answerChallenge(t, conn, seq, tokenMAC(sha256Hex("env-secret"), nonce))

	payload := readRegisterAck(t, conn)
	if payload["success"] != true {
		t.Fatalf("challenge with correct HMAC should register, got %v", payload)
	}
	waitForCond(t, time.Second, func() bool { return registeredWith(reg, "tk-ch-env") }, "tk-ch-env registered")
}

// TestRegisterChallengeDBTokenAccepted: DB-sourced token challenge passes;
// the server uses the TokenHash column directly as the HMAC key and refreshes
// LastSeenAt on a successful verify.
func TestRegisterChallengeDBTokenAccepted(t *testing.T) {
	db := newTokenTestDB(t)
	store := NewTokenStore(db)
	plain := mustCreateToken(t, store, "pixel-8", "")

	addr, reg := startTestListenerWithStore(t, store)
	conn, seq, nonce := dialRegisterChallenge(t, addr, "tk-ch-db")
	answerChallenge(t, conn, seq, tokenMAC(sha256Hex(plain), nonce))

	payload := readRegisterAck(t, conn)
	if payload["success"] != true {
		t.Fatalf("DB-token challenge should register, got %v", payload)
	}
	waitForCond(t, time.Second, func() bool { return registeredWith(reg, "tk-ch-db") }, "tk-ch-db registered")

	// Verify hit refreshes LastSeenAt (before completeRegistration, so success implies it was written)
	var rec models.AgentToken
	if err := db.First(&rec, 1).Error; err != nil {
		t.Fatalf("load token record: %v", err)
	}
	if rec.LastSeenAt == nil {
		t.Errorf("LastSeenAt should be touched on challenge verify")
	}
}

// TestRegisterChallengeWrongMACRejected: wrong HMAC -> ack success:false +
// not registered + disconnected.
func TestRegisterChallengeWrongMACRejected(t *testing.T) {
	addr, reg := startTestListenerWithTokens(t, "env-secret")

	conn, seq, nonce := dialRegisterChallenge(t, addr, "tk-ch-bad")
	answerChallenge(t, conn, seq, tokenMAC(sha256Hex("wrong-secret"), nonce))

	payload := readRegisterAck(t, conn)
	if payload["success"] != false {
		t.Fatalf("wrong HMAC should be rejected, got %v", payload)
	}
	time.Sleep(100 * time.Millisecond)
	if registeredWith(reg, "tk-ch-bad") {
		t.Errorf("agent with wrong HMAC must not be registered")
	}
	conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	if _, err := readFrameE(conn); err == nil {
		t.Errorf("server should close connection after failed challenge")
	}
}

// TestRegisterChallengeBoundTokenWrongAgentRejected: bound-token challenge;
// HMAC correct but agentId does not match the binding -> rejected.
func TestRegisterChallengeBoundTokenWrongAgentRejected(t *testing.T) {
	store := NewTokenStore(newTokenTestDB(t))
	plain := mustCreateToken(t, store, "pixel-8", "agent-pixel-8")

	addr, reg := startTestListenerWithStore(t, store)
	conn, seq, nonce := dialRegisterChallenge(t, addr, "agent-other")
	answerChallenge(t, conn, seq, tokenMAC(sha256Hex(plain), nonce))

	payload := readRegisterAck(t, conn)
	if payload["success"] != false {
		t.Fatalf("bound token beyond binding should be rejected, got %v", payload)
	}
	time.Sleep(100 * time.Millisecond)
	if registeredWith(reg, "agent-other") {
		t.Errorf("agent beyond binding must not be registered")
	}
	_ = conn
}

// TestRegisterChallengeDuplicateRegisterRejected: a second register on the
// same connection while a challenge is pending -> CAS rejects + disconnect
// (prevents concurrent double registration). The challenge goroutine winds
// down with the timeout, and the already-settled rejection path stays
// idempotent.
func TestRegisterChallengeDuplicateRegisterRejected(t *testing.T) {
	old := challengeTimeout
	challengeTimeout = 150 * time.Millisecond
	t.Cleanup(func() { challengeTimeout = old })

	addr, reg := startTestListenerWithTokens(t, "env-secret")

	conn, _, _ := dialRegisterChallenge(t, addr, "tk-ch-dup")
	// Without answering the challenge, inject a second register (protocol violation)
	sendMessage(t, conn, Notify, 0, map[string]any{
		"type": "agent.register", "agentId": "tk-ch-dup", "hostname": "ch-host",
		"challenge": true,
	})

	payload := readRegisterAck(t, conn)
	if payload["success"] != false {
		t.Fatalf("duplicate register during pending challenge should be rejected, got %v", payload)
	}
	time.Sleep(100 * time.Millisecond)
	if registeredWith(reg, "tk-ch-dup") {
		t.Errorf("duplicate register must not be registered")
	}
	// Wait for the challenge goroutine to wind down on timeout (150ms),
	// ensuring no in-flight reader before cleanup restores challengeTimeout
	time.Sleep(300 * time.Millisecond)
	_ = conn
}

// TestRegisterChallengeTimeoutNoAnswer: challenge times out without a response -> rejected + disconnected.
func TestRegisterChallengeTimeoutNoAnswer(t *testing.T) {
	old := challengeTimeout
	challengeTimeout = 150 * time.Millisecond
	t.Cleanup(func() { challengeTimeout = old })

	addr, reg := startTestListenerWithTokens(t, "env-secret")

	conn, _, _ := dialRegisterChallenge(t, addr, "tk-ch-timeout")
	// Do not answer; wait for the server's timeout decision
	payload := readRegisterAck(t, conn)
	if payload["success"] != false {
		t.Fatalf("unanswered challenge should be rejected on timeout, got %v", payload)
	}
	time.Sleep(100 * time.Millisecond)
	if registeredWith(reg, "tk-ch-timeout") {
		t.Errorf("unanswered agent must not be registered")
	}
	conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	if _, err := readFrameE(conn); err == nil {
		t.Errorf("server should close connection after challenge timeout")
	}
}
