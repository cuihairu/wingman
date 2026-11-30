package integration

import (
	"encoding/json"
	"net/http"
	"testing"
	"time"
)

// End to end: Dashboard creates a team (POST /api/teams) -> runtime agent connects and joins
// via team.join -> the join confirmation is pushed to the agent in real time via inbox.message
// (link verification for broken-link fixes A/B) -> status_report forwarded to the team's other
// online members (broken-link fix C) -> permission check (viewer 403).
func TestTeamCreateJoinInboxPush(t *testing.T) {
	env := newTestEnv(t)
	admin := env.login(t, "admin")
	viewer := env.login(t, "viewer")

	// 1. Dashboard creates the team (creator admin becomes the leader)
	res := env.do(t, "POST", "/api/teams", admin, map[string]any{
		"name":        "e2e-squad",
		"description": "integration test team",
	})
	if res.Status != http.StatusOK {
		t.Fatalf("create team: %d %s", res.Status, res.Body)
	}
	var createResp struct {
		Success bool `json:"success"`
		Data    struct {
			TeamID      string `json:"teamId"`
			Name        string `json:"name"`
			Description string `json:"description"`
			LeaderID    string `json:"leaderId"`
		} `json:"data"`
	}
	if err := json.Unmarshal(res.Body, &createResp); err != nil || !createResp.Success {
		t.Fatalf("decode create response: %v (%s)", err, res.Body)
	}
	teamID := createResp.Data.TeamID
	if teamID == "" {
		t.Fatal("teamId should not be empty")
	}
	if createResp.Data.Name != "e2e-squad" || createResp.Data.LeaderID != "admin" {
		t.Errorf("unexpected team data: %+v", createResp.Data)
	}

	// 2. The runtime agent connects and joins the team
	worker := newSimAgent(t, env.agentAddr, "it-team-agent", "team-host", func(string, map[string]any) map[string]any { return nil })
	worker.notify("team.join", map[string]any{"teamId": teamID, "memberId": "worker-1"})

	// 3. The join confirmation should be pushed in real time via inbox.message (not left only in the in-memory buffer)
	worker.waitForNotify(t, "inbox.message", 5*time.Second)

	// 4. Server-side team roster: leader (offline placeholder) + worker
	tm := env.listener.GetTeamManager()
	env.waitForAgentStatus(t, admin, "it-team-agent", "online") // ensure agent registration has completed
	waitUntil(t, 5*time.Second, "team roster should include worker", func() bool {
		members, err := tm.GetMemberAgents(teamID)
		if err != nil {
			return false
		}
		_, ok := members["worker-1"]
		return ok
	})

	// 5. After a second agent joins and reports status_report -> forwarded to the first agent
	peer := newSimAgent(t, env.agentAddr, "it-team-peer", "peer-host", func(string, map[string]any) map[string]any { return nil })
	peer.notify("team.join", map[string]any{"teamId": teamID, "memberId": "peer-1"})
	peer.waitForNotify(t, "inbox.message", 5*time.Second)

	peer.notify("team.status_report", map[string]any{
		"teamId": teamID, "memberId": "peer-1",
		"status": map[string]any{"hp": 77},
	})
	worker.waitForNotify(t, "inbox.message", 5*time.Second) // worker receives the peer's forward

	// 6. viewer lacks agents:manage -> 403
	res = env.do(t, "POST", "/api/teams", viewer, map[string]any{"name": "sneaky"})
	if res.Status != http.StatusForbidden {
		t.Fatalf("viewer create team: expected 403, got %d %s", res.Status, res.Body)
	}
}
