package handlers

import (
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/gin-gonic/gin"
)

// setupTeamRouter wires up team routes (asAdmin bypasses JWT): create + list + get + team-scoped push.
func setupTeamRouter(t *testing.T) (*gin.Engine, *agent.TeamManager) {
	t.Helper()
	gin.SetMode(gin.TestMode)
	tm := agent.NewTeamManager()
	h := NewTeamHandler(newDB(t), tm)
	r := gin.New()
	r.POST("/api/teams", asAdmin(7), h.HandleCreate)
	r.GET("/api/teams", asAdmin(7), h.HandleList)
	r.GET("/api/teams/:teamId", asAdmin(7), h.HandleGet)
	r.POST("/api/teams/:teamId/messages", asAdmin(7), h.HandleSendMessage)
	return r, tm
}

func TestTeamHandlerCreateSuccess(t *testing.T) {
	r, tm := setupTeamRouter(t)

	w := doJSON(r, "POST", "/api/teams", map[string]any{
		"name":        "  night-farm  ",
		"description": "夜间挂机协同", // i18n-keep
	})
	if w.Code != http.StatusOK {
		t.Fatalf("create team: expected 200, got %d %s", w.Code, w.Body.String())
	}
	if !strings.Contains(w.Body.String(), `"success":true`) {
		t.Errorf("expected success:true, got %s", w.Body.String())
	}

	// Read back via TeamManager: the creator (admin, user_id=7) becomes the leader, name has surrounding whitespace trimmed
	var resp struct {
		Data map[string]any `json:"data"`
	}
	if err := json.Unmarshal(w.Body.Bytes(), &resp); err != nil || resp.Data["teamId"] == nil {
		t.Fatalf("decode create response: %v (%s)", err, w.Body.String())
	}
	teamID, _ := resp.Data["teamId"].(string)
	info, err := tm.GetTeamInfo(teamID)
	if err != nil {
		t.Fatal(err)
	}
	if info["name"] != "night-farm" {
		t.Errorf("name should be trimmed, got %v", info["name"])
	}
	if info["leaderId"] != "admin" {
		t.Errorf("creator should be leader, got %v", info["leaderId"])
	}
	if info["description"] != "夜间挂机协同" { // i18n-keep
		t.Errorf("description mismatch: %v", info["description"])
	}
	if !strings.HasPrefix(teamID, "team_") {
		t.Errorf("teamId should have team_ prefix, got %s", teamID)
	}
}

func TestTeamHandlerCreateRejectsBlankName(t *testing.T) {
	r, _ := setupTeamRouter(t)

	w := doJSON(r, "POST", "/api/teams", map[string]any{"name": "   "})
	if w.Code != http.StatusBadRequest {
		t.Fatalf("blank name: expected 400, got %d %s", w.Code, w.Body.String())
	}
	if !strings.Contains(w.Body.String(), "team name is required") {
		t.Errorf("unexpected error message: %s", w.Body.String())
	}
}

func TestTeamHandlerCreateRejectsMissingBody(t *testing.T) {
	r, _ := setupTeamRouter(t)

	// Missing required name field -> binding failure
	w := doJSON(r, "POST", "/api/teams", map[string]any{"description": "no name"})
	if w.Code != http.StatusBadRequest {
		t.Fatalf("missing name: expected 400, got %d %s", w.Code, w.Body.String())
	}
	// Invalid JSON
	w = doJSON(r, "POST", "/api/teams", nil)
	// With a nil body doJSON sends an empty body; ShouldBindJSON should report EOF -> 400
	if w.Code != http.StatusBadRequest {
		t.Fatalf("empty body: expected 400, got %d %s", w.Code, w.Body.String())
	}
}

func TestTeamHandlerListAndGet(t *testing.T) {
	r, tm := setupTeamRouter(t)

	// Create two teams and join members (including a human member with no device bound)
	w := doJSON(r, "POST", "/api/teams", map[string]any{"name": "b-team"})
	teamB := mustTeamID(t, w)
	w = doJSON(r, "POST", "/api/teams", map[string]any{"name": "a-team"})
	teamA := mustTeamID(t, w)
	for _, memberID := range []string{"m-2", "m-1"} {
		if err := tm.JoinTeam(teamA, memberID, "agent-"+memberID); err != nil {
			t.Fatal(err)
		}
	}
	if err := tm.JoinTeam(teamA, "m-human", ""); err != nil {
		t.Fatal(err)
	}

	// List: ascending by teamId, both teams present, member counts correct
	w = doJSON(r, "GET", "/api/teams", nil)
	if w.Code != http.StatusOK {
		t.Fatalf("list: %d %s", w.Code, w.Body.String())
	}
	var listResp struct {
		Data []map[string]any `json:"data"`
	}
	if err := json.Unmarshal(w.Body.Bytes(), &listResp); err != nil || len(listResp.Data) != 2 {
		t.Fatalf("list should have 2 teams, got %v (%v)", listResp.Data, err)
	}
	if listResp.Data[0]["teamId"] != teamB || listResp.Data[1]["teamId"] != teamA {
		// teamId is the creation sequence: b-team was created first, so team_1 < team_2; list sorts ascending by teamId
		t.Errorf("list should be sorted by teamId: %v %v",
			listResp.Data[0]["teamId"], listResp.Data[1]["teamId"])
	}

	// Get: base fields + memberAgents (member -> device)
	w = doJSON(r, "GET", "/api/teams/"+teamA, nil)
	if w.Code != http.StatusOK {
		t.Fatalf("get: %d %s", w.Code, w.Body.String())
	}
	var getResp struct {
		Data map[string]any `json:"data"`
	}
	if err := json.Unmarshal(w.Body.Bytes(), &getResp); err != nil {
		t.Fatalf("decode get: %v", err)
	}
	agents, _ := getResp.Data["memberAgents"].(map[string]any)
	if agents["m-1"] != "agent-m-1" || agents["m-human"] != "" {
		t.Errorf("memberAgents mismatch: %v", getResp.Data["memberAgents"])
	}
	// The leader (admin) becomes a member at creation (empty agentID); plus the 3 JoinTeam members = 4 total
	if members, _ := getResp.Data["members"].([]any); len(members) != 4 {
		t.Errorf("members should have 4 entries, got %v", getResp.Data["members"])
	}

	// Nonexistent team -> 404
	if w := doJSON(r, "GET", "/api/teams/team_missing", nil); w.Code != http.StatusNotFound {
		t.Errorf("missing team should 404, got %d", w.Code)
	}
}

func TestTeamHandlerSendMessageDeliversToBoundMembers(t *testing.T) {
	r, tm := setupTeamRouter(t)

	// Capture notification callbacks: TeamManager invokes the notifier in order as messages arrive (FrameListener side delivers inbox.message)
	type delivery struct {
		agentID string
		msgID   string
		msgType string
	}
	// The buffer must hold all JoinTeam broadcasts (two per member, including agentID="") plus this push;
	// otherwise the synchronous callback blocks while tm.mu is held and deadlocks the test
	delivered := make(chan delivery, 64)
	tm.SetMessageNotifier(func(agentID string, msg *agent.InboxMessage) {
		delivered <- delivery{agentID: agentID, msgID: msg.MsgID, msgType: msg.Type}
	})

	w := doJSON(r, "POST", "/api/teams", map[string]any{"name": "push-team"})
	teamID := mustTeamID(t, w)
	// Join out of order: two members with bound devices + one human member with no device
	for memberID, agentID := range map[string]string{
		"m-3": "agent-3", "m-1": "agent-1", "m-human": "",
	} {
		if err := tm.JoinTeam(teamID, memberID, agentID); err != nil {
			t.Fatal(err)
		}
	}
	// JoinTeam itself broadcasts team.joined / team.member_joined; drain first so only this push is asserted
	for len(delivered) > 0 {
		<-delivered
	}

	w = doJSON(r, "POST", "/api/teams/"+teamID+"/messages", map[string]any{
		"messageType": "system.notice",
		"payload":     map[string]any{"title": "维护窗口", "window": "02:00-03:00"}, // i18n-keep
	})
	if w.Code != http.StatusOK {
		t.Fatalf("send: %d %s", w.Code, w.Body.String())
	}
	var resp struct {
		Data struct {
			TeamID    string `json:"teamId"`
			Total     int    `json:"total"`
			Delivered int    `json:"delivered"`
			Skipped   int    `json:"skipped"`
			Results   []struct {
				MemberID string `json:"memberId"`
				AgentID  string `json:"agentId"`
				MsgID    string `json:"msgId"`
				Skipped  string `json:"skipped"`
			} `json:"results"`
		} `json:"data"`
	}
	if err := json.Unmarshal(w.Body.Bytes(), &resp); err != nil {
		t.Fatalf("decode: %v (%s)", err, w.Body.String())
	}
	// The leader admin becomes a member at creation (empty agentID) and is counted in both total and skipped
	if resp.Data.Total != 4 || resp.Data.Delivered != 2 || resp.Data.Skipped != 2 {
		t.Errorf("summary mismatch: total=%d delivered=%d skipped=%d",
			resp.Data.Total, resp.Data.Delivered, resp.Data.Skipped)
	}
	if len(resp.Data.Results) != 4 {
		t.Fatalf("results should have 4 entries, got %d", len(resp.Data.Results))
	}
	// Results sorted ascending by memberID: admin, m-1, m-3, m-human
	if resp.Data.Results[0].MemberID != "admin" || resp.Data.Results[0].Skipped == "" {
		t.Errorf("first result should be the leader with no device bound: %+v", resp.Data.Results[0])
	}
	if resp.Data.Results[1].MemberID != "m-1" || resp.Data.Results[1].MsgID == "" {
		t.Errorf("second result should be m-1 with a msgId: %+v", resp.Data.Results[1])
	}
	if resp.Data.Results[2].MemberID != "m-3" || resp.Data.Results[2].AgentID != "agent-3" {
		t.Errorf("third result should be m-3 bound to agent-3: %+v", resp.Data.Results[2])
	}
	if resp.Data.Results[3].MemberID != "m-human" || resp.Data.Results[3].Skipped == "" {
		t.Errorf("fourth result should be the unbound human member: %+v", resp.Data.Results[3])
	}

	// Notifier fires once per enqueued entry (one each for the members with bound devices); payload type matches
	if n := len(delivered); n != 2 {
		t.Fatalf("notifier should fire 2 times, got %d", n)
	}
	seen := map[string]bool{}
	for {
		got := <-delivered
		if got.msgType != "system.notice" {
			t.Errorf("notifier should deliver the pushed type, got %+v", got)
		}
		if got.msgID == "" || got.agentID == "" {
			t.Errorf("notifier should carry agentId and msgId: %+v", got)
		}
		seen[got.agentID] = true
		if len(delivered) == 0 {
			break
		}
	}
	if !seen["agent-1"] || !seen["agent-3"] {
		t.Errorf("notifier should cover both bound members, got %v", seen)
	}

	// The message lands in the target agent's inbox buffer (not lost even while offline)
	messages := tm.GetMessages("agent-3", 10)
	notices := 0
	for _, msg := range messages {
		if msg["type"] == "system.notice" {
			notices++
			if got, _ := msg["payload"].(map[string]any)["title"]; got != "维护窗口" { // i18n-keep
				t.Errorf("payload should be passed through, got %v", got)
			}
		}
	}
	if notices != 1 {
		t.Errorf("agent-3 inbox should hold exactly one notice, got %d in %v", notices, messages)
	}
	// The member without a bound device must not receive this push (JoinTeam may have created an entry for agentId="")
	for _, msg := range tm.GetMessages("", 10) {
		if msg["type"] == "system.notice" {
			t.Errorf("the unbound member should not receive the push: %v", msg)
		}
	}
}

func TestTeamHandlerSendMessageRejects(t *testing.T) {
	r, _ := setupTeamRouter(t)

	// Nonexistent team -> 404
	w := doJSON(r, "POST", "/api/teams/team_missing/messages", map[string]any{
		"messageType": "system.notice",
	})
	if w.Code != http.StatusNotFound {
		t.Errorf("missing team should 404, got %d %s", w.Code, w.Body.String())
	}
	// Blank messageType -> 400
	w = doJSON(r, "POST", "/api/teams/team_missing/messages", map[string]any{"payload": map[string]any{}})
	if w.Code != http.StatusBadRequest {
		t.Errorf("blank messageType should 400, got %d %s", w.Code, w.Body.String())
	}
}

// mustTeamID extracts teamId from a create-team response (Fatal on failure)
func mustTeamID(t *testing.T, w *httptest.ResponseRecorder) string {
	t.Helper()
	if w.Code != http.StatusOK {
		t.Fatalf("create team: %d %s", w.Code, w.Body.String())
	}
	var resp struct {
		Data map[string]any `json:"data"`
	}
	if err := json.Unmarshal(w.Body.Bytes(), &resp); err != nil {
		t.Fatalf("decode create response: %v", err)
	}
	teamID, _ := resp.Data["teamId"].(string)
	if teamID == "" {
		t.Fatalf("create response has no teamId: %s", w.Body.String())
	}
	return teamID
}
