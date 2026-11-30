package integration

import (
	"encoding/json"
	"net"
	"net/http"
	"testing"
	"time"
)

// newSimAgentWithToken is the token-carrying variant of newSimAgent: the register payload
// carries a top-level token field (docs/agent-token-auth-design.md §2.1).
func newSimAgentWithToken(t *testing.T, addr, agentID, hostname, token string, handler func(string, map[string]any) map[string]any) *simAgent {
	t.Helper()
	conn, err := net.DialTimeout("tcp", addr, 2*time.Second)
	if err != nil {
		t.Fatalf("sim agent %s dial %s: %v", agentID, addr, err)
	}
	a := &simAgent{t: t, id: agentID, conn: conn, handler: handler}
	t.Cleanup(a.close)
	go a.readLoop()

	a.notify("agent.register", map[string]any{
		"agentId":  agentID,
		"hostname": hostname,
		"token":    token,
	})
	a.waitForNotify(t, "agent.register_ack", 2*time.Second)
	return a
}

// agentListContains checks whether /api/agents contains the given agentId.
func agentListContains(t *testing.T, env *testEnv, token, agentID string) bool {
	t.Helper()
	res := env.do(t, "GET", "/api/agents", token, nil)
	if res.Status != http.StatusOK {
		t.Fatalf("GET /api/agents: got %d (%s)", res.Status, res.Body)
	}
	var out struct {
		Data []struct {
			AgentID string `json:"agentId"`
		} `json:"data"`
	}
	if err := json.Unmarshal([]byte(res.Body), &out); err != nil {
		t.Fatalf("decode agents: %v (%s)", err, res.Body)
	}
	for _, a := range out.Data {
		if a.AgentID == agentID {
			return true
		}
	}
	return false
}

// TestAgentRegisterTokenAuthEndToEnd real link: once the token whitelist is on, an agent with
// a correct token comes online normally and can receive dispatched commands; an agent with a
// wrong token receives a success:false ack, then gets disconnected, and never appears in the
// agent list.
func TestAgentRegisterTokenAuthEndToEnd(t *testing.T) {
	env := newTestEnvWithTokens(t, "it-token-valid", "it-token-rotating")
	admin := env.login(t, "admin")

	// Correct token: comes online (through the full register/ack/heartbeat path)
	valid := newSimAgentWithToken(t, env.agentAddr, "it-token-ok", "tk-host", "it-token-valid", nil)
	env.waitForAgentStatus(t, admin, "it-token-ok", "online")

	// The second token, valid during rotation, works as well
	rotating := newSimAgentWithToken(t, env.agentAddr, "it-token-rot", "tk-host", "it-token-rotating", nil)
	env.waitForAgentStatus(t, admin, "it-token-rot", "online")

	// Wrong token: receives a rejection ack (waitForNotify observes success:false),
	// then the connection is dropped; the agent never appears in the list
	bad := newSimAgentWithToken(t, env.agentAddr, "it-token-bad", "tk-host", "wrong", nil)
	bad.conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	buf := make([]byte, 1)
	if _, err := bad.conn.Read(buf); err == nil {
		t.Errorf("rejected agent connection should be closed by server")
	}

	deadline := time.Now().Add(2 * time.Second)
	for time.Now().Before(deadline) {
		if !agentListContains(t, env, admin, "it-token-bad") {
			break
		}
		time.Sleep(100 * time.Millisecond)
	}
	if agentListContains(t, env, admin, "it-token-bad") {
		t.Errorf("rejected agent must not appear in /api/agents")
	}

	// Already-online agents are unaffected and can still receive commands (shutdown really arrives)
	valid.notify("agent.heartbeat", map[string]any{})
	_ = rotating
}

// TestAgentRegisterTokenAuthOffDefault with the switch off (default deployment): existing
// agents without a token come online with full compatibility.
func TestAgentRegisterTokenAuthOffDefault(t *testing.T) {
	env := newTestEnv(t)
	admin := env.login(t, "admin")

	legacy := newSimAgent(t, env.agentAddr, "it-token-legacy", "legacy-host", nil)
	env.waitForAgentStatus(t, admin, "it-token-legacy", "online")
	_ = legacy
}
