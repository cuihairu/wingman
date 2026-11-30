package integration

import (
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/gorilla/websocket"
)

// TestRBACAgentOperationPermissions verifies the permission matrix under the real middleware
// chain: JWT auth -> role/permission resolution (admin wildcard, operator fine-grained,
// viewer read-only) -> agent operations.
func TestRBACAgentOperationPermissions(t *testing.T) {
	env := newTestEnv(t)
	admin := env.login(t, "admin")
	operator := env.login(t, "operator")
	viewer := env.login(t, "viewer")

	a := newSimAgent(t, env.agentAddr, "it-rbac-agent", "rbac-host", nil)
	env.waitForAgentStatus(t, admin, "it-rbac-agent", "online")

	// When dispatching run_script the server reads the script content (content inlined), so write it to disk first
	if err := os.WriteFile(filepath.Join(env.scriptsDir, "rbac.lua"),
		[]byte("print('rbac')"), 0o644); err != nil {
		t.Fatalf("write rbac.lua: %v", err)
	}

	validSteps := []map[string]any{{"id": "s1", "script": "rbac.lua"}}

	cases := []struct {
		name   string
		method string
		path   string
		token  string
		body   any
		want   int
	}{
		// Auth layer: no token -> 401
		{"list agents without a token", "GET", "/api/agents", "", nil, http.StatusUnauthorized},
		{"list agents with a malformed token", "GET", "/api/agents", "garbage.token.sig", nil, http.StatusUnauthorized},

		// Read-only tier: every logged-in user
		{"viewer lists agents", "GET", "/api/agents", viewer, nil, http.StatusOK},
		{"viewer views a single agent", "GET", "/api/agents/it-rbac-agent", viewer, nil, http.StatusOK},
		{"viewer lists scripts", "GET", "/api/scripts", viewer, nil, http.StatusOK},
		{"operator lists agents", "GET", "/api/agents", operator, nil, http.StatusOK},

		// agents:manage: viewer lacks it -> 403; operator has it -> 200
		{"viewer shuts down an agent -> 403", "POST", "/api/agents/it-rbac-agent/shutdown", viewer, nil, http.StatusForbidden},
		{"viewer sets agent tags -> 403", "PUT", "/api/agents/it-rbac-agent/tags", viewer, map[string]any{"tags": []string{"x"}}, http.StatusForbidden},

		// scripts:run: viewer lacks it -> 403; operator has it -> 200 (agent online)
		{"viewer runs a script -> 403", "POST", "/api/scripts/run", viewer, map[string]any{"path": "rbac.lua"}, http.StatusForbidden},
		{"operator runs a script", "POST", "/api/scripts/run", operator, map[string]any{"path": "rbac.lua"}, http.StatusOK},

		// workflows:run: viewer lacks it -> 403; operator has it -> 200
		{"viewer submits a workflow -> 403", "POST", "/api/workflows", viewer, map[string]any{"name": "v", "steps": validSteps}, http.StatusForbidden},
		{"operator submits a workflow", "POST", "/api/workflows", operator, map[string]any{"name": "op", "steps": validSteps}, http.StatusOK},

		// scripts:edit: viewer lacks it -> 403
		{"viewer creates a script -> 403", "POST", "/api/scripts", viewer, map[string]any{"name": "v.lua"}, http.StatusForbidden},

		// /api/v1 write endpoints are RoleRequired(admin): even operator is rejected
		{"operator POST /api/v1/screenshot → 403", "POST", "/api/v1/screenshot", operator, map[string]any{"image": "eA=="}, http.StatusForbidden},
		{"admin POST /api/v1/screenshot", "POST", "/api/v1/screenshot", admin, map[string]any{"image": "eA==", "width": 1, "height": 1}, http.StatusOK},

		// agents:manage wrap-up: operator shuts down the agent (last, since the agent will go offline)
		{"operator shuts down the agent", "POST", "/api/agents/it-rbac-agent/shutdown", operator, nil, http.StatusOK},
	}
	for _, tc := range cases {
		res := env.do(t, tc.method, tc.path, tc.token, tc.body)
		if res.Status != tc.want {
			t.Errorf("%s: %s %s got %d want %d (%s)", tc.name, tc.method, tc.path, res.Status, tc.want, res.Body)
		}
	}

	// The shutdown and run_script commands really reached the agent
	cmds := a.waitForCommands(t, "system.shutdown", 1, 3*time.Second)
	if cmds[0].Method != "system.shutdown" {
		t.Errorf("shutdown command method name: got %q", cmds[0].Method)
	}
	a.waitForCommands(t, "run_script", 1, 3*time.Second)

	// After operator's shutdown takes effect: agent offline (audit written + status linkage)
	env.waitForAgentStatus(t, admin, "it-rbac-agent", "offline")

	// A disabled user cannot log in
	env.loginWith(t, "ghostop", http.StatusForbidden)

	// WebSocket without a valid token: handshake rejected (HTTP 401)
	wsURL := strings.Replace(env.httpSrv.URL, "http://", "ws://", 1) + "/ws"
	_, resp, err := websocket.DefaultDialer.Dial(wsURL, nil)
	if err == nil {
		t.Error("WS handshake without a token should fail")
	} else if resp == nil || resp.StatusCode != http.StatusUnauthorized {
		t.Errorf("WS handshake status without a token: got %v want 401", resp)
	}
}
