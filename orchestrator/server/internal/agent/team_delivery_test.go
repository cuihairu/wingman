package agent

import (
	"encoding/binary"
	"encoding/json"
	"net"
	"sync"
	"testing"
	"time"
)

// ---------- TeamManager unit: notifier / RemoveAgent / CreateTeamNamed ----------

type recordedPush struct {
	agentID string
	msgType string
	msgID   string
}

type pushRecorder struct {
	mu    sync.Mutex
	calls []recordedPush
}

func (r *pushRecorder) note(agentID string, msg *InboxMessage) {
	r.mu.Lock()
	defer r.mu.Unlock()
	r.calls = append(r.calls, recordedPush{agentID: agentID, msgType: msg.Type, msgID: msg.MsgID})
}

func (r *pushRecorder) snapshot() []recordedPush {
	r.mu.Lock()
	defer r.mu.Unlock()
	return append([]recordedPush{}, r.calls...)
}

// SetMessageNotifier: the notifier should be called synchronously after a message is enqueued.
func TestSetMessageNotifierInvokedOnEnqueue(t *testing.T) {
	tm := NewTeamManager()
	rec := &pushRecorder{}
	tm.SetMessageNotifier(rec.note)

	msgID := tm.SendMessageToAgent("agent-a", "task.assign", map[string]any{"taskId": "t1"})

	calls := rec.snapshot()
	if len(calls) != 1 {
		t.Fatalf("expected 1 notifier call, got %d", len(calls))
	}
	if calls[0].agentID != "agent-a" || calls[0].msgType != "task.assign" || calls[0].msgID != msgID {
		t.Errorf("unexpected call: %+v (want msgID %s)", calls[0], msgID)
	}
	// Message remains in the in-memory buffer as well
	if msgs := tm.GetMessages("agent-a", 10); len(msgs) != 1 {
		t.Errorf("message should stay buffered, got %d", len(msgs))
	}
}

// CreateTeamNamed: the creator becomes the leader; name/description are readable back via GetTeamInfo.
func TestCreateTeamNamedSemantics(t *testing.T) {
	tm := NewTeamManager()
	team := tm.CreateTeamNamed("夜间小队", "挂机协同", "alice", "")                            // i18n-keep
	if team.Name != "夜间小队" || team.Description != "挂机协同" || team.LeaderID != "alice" { // i18n-keep
		t.Fatalf("unexpected team: %+v", team)
	}
	if team.Members["alice"] != "" {
		t.Errorf("creator should be mapped as leader member, got %v", team.Members)
	}

	info, err := tm.GetTeamInfo(team.TeamID)
	if err != nil {
		t.Fatal(err)
	}
	if info["name"] != "夜间小队" || info["description"] != "挂机协同" || info["leaderId"] != "alice" { // i18n-keep
		t.Errorf("team info mismatch: %v", info)
	}
}

// RemoveAgent: clears the inbox, removes all team memberships, notifies remaining members; empty teams disband.
func TestRemoveAgentCleansAndNotifies(t *testing.T) {
	tm := NewTeamManager()
	rec := &pushRecorder{}
	tm.SetMessageNotifier(rec.note)

	team1 := tm.CreateTeam("L1", "agent-L1")
	if err := tm.JoinTeam(team1.TeamID, "m1", "agent-m1"); err != nil {
		t.Fatal(err)
	}
	team2 := tm.CreateTeam("L2", "agent-L2")
	if err := tm.JoinTeam(team2.TeamID, "m1", "agent-m1"); err != nil {
		t.Fatal(err)
	}
	// Team owned solely by the same agent (only member) → should disband after RemoveAgent
	team3 := tm.CreateTeam("m1", "agent-m1")

	tm.SendMessageToAgent("agent-m1", "task", map[string]any{"n": 1})

	tm.RemoveAgent("agent-m1")

	// Inbox cleared
	if msgs := tm.GetMessages("agent-m1", 10); len(msgs) != 0 {
		t.Errorf("inbox should be cleared, got %d messages", len(msgs))
	}
	// Both teams left with only the leader
	for _, tc := range []struct{ name, teamID string }{{"team1", team1.TeamID}, {"team2", team2.TeamID}} {
		members, err := tm.GetMemberAgents(tc.teamID)
		if err != nil {
			t.Fatalf("%s: %v", tc.name, err)
		}
		if len(members) != 1 {
			t.Errorf("%s: expected only leader left, got %v", tc.name, members)
		}
	}
	// Empty team disbanded
	if _, err := tm.GetTeamInfo(team3.TeamID); err == nil {
		t.Error("team with only the removed agent should be disbanded")
	}
	// Remaining members (both teams' leaders) receive member_left; memberId is the removed member's memberID
	waitForCond(t, time.Second, func() bool {
		return hasBufferedType(tm, "agent-L1", "team.member_left") && hasBufferedType(tm, "agent-L2", "team.member_left")
	}, "remaining leaders should each receive one member_left notice")
	msgs := tm.GetMessages("agent-L1", 10)
	last := msgs[len(msgs)-1]
	if last["type"] != "team.member_left" || last["payload"].(map[string]any)["memberId"] != "m1" {
		t.Errorf("unexpected member_left notice: %v", last)
	}
}

// hasBufferedType reports whether the agent's inbox buffer contains a message of the given type.
func hasBufferedType(tm *TeamManager, agentID, msgType string) bool {
	for _, m := range tm.GetMessages(agentID, 50) {
		if m["type"] == msgType {
			return true
		}
	}
	return false
}

// readNonPushFrame reads the next frame that is not an inbox.message push. Real-time message
// pushes (new feature) may jump ahead of the server reply; tests asserting replies skip push frames via this helper.
func readNonPushFrame(t *testing.T, conn net.Conn, wantSubstr string) frame {
	t.Helper()
	for i := 0; i < 10; i++ {
		conn.SetReadDeadline(time.Now().Add(2 * time.Second))
		f := readFrame(t, conn)
		var payload map[string]any
		if err := json.Unmarshal(f.body, &payload); err == nil && payload["type"] == "inbox.message" {
			continue
		}
		if contains(string(f.body), wantSubstr) {
			return f
		}
		t.Fatalf("expected frame containing %s, got %s", wantSubstr, string(f.body))
	}
	t.Fatalf("no frame containing %s after skipping push frames", wantSubstr)
	return frame{}
}

// ---------- End-to-end (TCP): inbox.message real-time push ----------

// Message enqueued while the agent is online → the connection should receive an inbox.message notify (contract aligned with the runtime inbox module).
func TestInboxMessagePushedToOnlineAgent(t *testing.T) {
	registry := newRecordingRegistry()
	listener, addr := startTestListener(t, registry, &recordingBroadcaster{})
	conn := dialAndRegister(t, addr, "push-agent")
	tm := listener.GetTeamManager()

	msgID := tm.SendMessageToAgent("push-agent", "task.assign", map[string]any{"taskId": "t1"})

	conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	frame := readFrame(t, conn)
	if frame.msgType != Notify {
		t.Fatalf("expected Notify frame, got %d", frame.msgType)
	}
	var payload map[string]any
	if err := json.Unmarshal(frame.body, &payload); err != nil {
		t.Fatalf("decode push: %v", err)
	}
	if payload["type"] != "inbox.message" {
		t.Errorf("expected inbox.message, got %v", payload["type"])
	}
	if payload["messageType"] != "task.assign" {
		t.Errorf("expected messageType task.assign, got %v", payload["messageType"])
	}
	if payload["msgId"] != msgID {
		t.Errorf("expected msgId %s, got %v", msgID, payload["msgId"])
	}
	payloadObj, _ := payload["payload"].(map[string]any)
	if payloadObj == nil || payloadObj["taskId"] != "t1" {
		t.Errorf("unexpected payload: %v", payload["payload"])
	}
	if ts, _ := payload["timestamp"].(float64); ts <= 0 {
		t.Errorf("expected positive timestamp, got %v", payload["timestamp"])
	}
}

// team.join full path: the join confirmation (team.joined) should be pushed to the new member in real time;
// the offline leader's member_joined notice stays in the in-memory buffer.
func TestTeamJoinDeliversJoinedMessageAndBuffersOffline(t *testing.T) {
	registry := newRecordingRegistry()
	listener, addr := startTestListener(t, registry, &recordingBroadcaster{})
	conn := dialAndRegister(t, addr, "join-agent")
	tm := listener.GetTeamManager()
	team := tm.CreateTeam("boss", "agent-boss") // leader offline

	sendMessage(t, conn, Notify, 0, map[string]any{
		"type": "team.join", "teamId": team.TeamID, "memberId": "m1",
	})

	// New member receives inbox.message in real time (messageType=team.joined)
	conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	frame := readFrame(t, conn)
	var payload map[string]any
	if err := json.Unmarshal(frame.body, &payload); err != nil {
		t.Fatalf("decode: %v", err)
	}
	if payload["type"] != "inbox.message" || payload["messageType"] != "team.joined" {
		t.Fatalf("expected inbox.message(team.joined), got %v / %v", payload["type"], payload["messageType"])
	}
	if payloadObj, _ := payload["payload"].(map[string]any); payloadObj == nil || payloadObj["leaderId"] != "boss" {
		t.Errorf("joined payload should carry leaderId, got %v", payload["payload"])
	}

	// Offline leader: member_joined should stay buffered (no disconnect, no cleanup)
	waitForCond(t, time.Second, func() bool {
		for _, m := range tm.GetMessages("agent-boss", 10) {
			if m["type"] == "team.member_joined" {
				return true
			}
		}
		return false
	}, "offline leader should have buffered member_joined")
}

// team.status_report should be forwarded to the team's other members: online members get a real-time push,
// offline members get it buffered, and the reporter does not receive it.
func TestTeamStatusReportForwardedToMembers(t *testing.T) {
	registry := newRecordingRegistry()
	listener, addr := startTestListener(t, registry, &recordingBroadcaster{})
	connM1 := dialAndRegister(t, addr, "sr-agent-m1")
	connM2 := dialAndRegister(t, addr, "sr-agent-m2")
	tm := listener.GetTeamManager()
	team := tm.CreateTeam("sr-leader", "sr-agent-leader") // leader offline
	if err := tm.JoinTeam(team.TeamID, "m1", "sr-agent-m1"); err != nil {
		t.Fatal(err)
	}
	if err := tm.JoinTeam(team.TeamID, "m2", "sr-agent-m2"); err != nil {
		t.Fatal(err)
	}
	// Consume each connection's team.joined push
	connM1.SetReadDeadline(time.Now().Add(2 * time.Second))
	readFrame(t, connM1)
	connM2.SetReadDeadline(time.Now().Add(2 * time.Second))
	readFrame(t, connM2)

	sendMessage(t, connM1, Notify, 0, map[string]any{
		"type": "team.status_report", "teamId": team.TeamID, "memberId": "m1",
		"status": map[string]any{"hp": 88},
	})

	// m2 receives the forwarded report in real time
	connM2.SetReadDeadline(time.Now().Add(2 * time.Second))
	frame := readFrame(t, connM2)
	var payload map[string]any
	if err := json.Unmarshal(frame.body, &payload); err != nil {
		t.Fatalf("decode: %v", err)
	}
	if payload["type"] != "inbox.message" || payload["messageType"] != "team.status_report" {
		t.Fatalf("expected inbox.message(team.status_report), got %v / %v", payload["type"], payload["messageType"])
	}
	body, _ := payload["payload"].(map[string]any)
	if body == nil || body["memberId"] != "m1" || body["teamId"] != team.TeamID {
		t.Errorf("unexpected forwarded payload: %v", payload["payload"])
	}
	if status, _ := body["status"].(map[string]any); status == nil || status["hp"] != float64(88) {
		t.Errorf("status should be forwarded verbatim, got %v", body["status"])
	}

	// m1 (the reporter) should not receive any forwarding: its push queue only had the
	// member_joined from m2 joining earlier; send a new probe message to m1 and if a
	// status_report forward appears before the probe, it is a leak.
	tm.SendMessageToAgent("sr-agent-m1", "probe", nil)
	foundProbe := false
	for i := 0; i < 5 && !foundProbe; i++ {
		connM1.SetReadDeadline(time.Now().Add(2 * time.Second))
		probe := readFrame(t, connM1)
		var probePayload map[string]any
		if err := json.Unmarshal(probe.body, &probePayload); err != nil {
			t.Fatalf("decode probe: %v", err)
		}
		switch probePayload["messageType"] {
		case "probe":
			foundProbe = true
		case "team.status_report":
			t.Errorf("reporter should not receive forwarded status_report, got %v", probePayload["messageType"])
		}
	}
	if !foundProbe {
		t.Error("probe message was never delivered to the reporter")
	}

	// Offline leader keeps it buffered
	waitForCond(t, time.Second, func() bool {
		for _, m := range tm.GetMessages("sr-agent-leader", 10) {
			if m["type"] == "team.status_report" {
				return true
			}
		}
		return false
	}, "offline leader should have buffered status_report")
}

// ---------- Disconnect cleanup (readLoop defer → TeamManager.RemoveAgent) ----------

// After an agent disconnects: team membership removed, inbox cleared, remaining members receive member_left.
func TestDisconnectCleansInboxAndTeamMembership(t *testing.T) {
	registry := newRecordingRegistry()
	listener, addr := startTestListener(t, registry, &recordingBroadcaster{})
	conn := dialAndRegister(t, addr, "cleanup-agent")
	tm := listener.GetTeamManager()
	team := tm.CreateTeam("cl-leader", "cl-agent-leader")
	if err := tm.JoinTeam(team.TeamID, "cl-m1", "cleanup-agent"); err != nil {
		t.Fatal(err)
	}
	tm.SendMessageToAgent("cleanup-agent", "task", map[string]any{"n": 1})
	// Consume the joined push
	conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	readFrame(t, conn)

	conn.Close()
	waitForCond(t, 2*time.Second, func() bool {
		members, err := tm.GetMemberAgents(team.TeamID)
		return err == nil && len(members) == 1
	}, "disconnected agent should be removed from team")

	if msgs := tm.GetMessages("cleanup-agent", 10); len(msgs) != 0 {
		t.Errorf("inbox of disconnected agent should be cleared, got %d", len(msgs))
	}
	// Offline leader receives the buffered member_left
	waitForCond(t, time.Second, func() bool {
		for _, m := range tm.GetMessages("cl-agent-leader", 10) {
			if m["type"] == "team.member_left" {
				return true
			}
		}
		return false
	}, "offline leader should receive member_left notice")
}

// Reconnect race: with two active connections for the same agentID, the old connection's disconnect must not clear the new session's state.
func TestDisconnectCleanupSkippedWhenAnotherConnHoldsAgent(t *testing.T) {
	registry := newRecordingRegistry()
	listener, addr := startTestListener(t, registry, &recordingBroadcaster{})
	conn1 := dialAndRegister(t, addr, "dual-agent")
	conn2 := dialAndRegister(t, addr, "dual-agent")
	tm := listener.GetTeamManager()
	team := tm.CreateTeam("dual-leader", "dual-agent-leader")
	if err := tm.JoinTeam(team.TeamID, "dual-m1", "dual-agent"); err != nil {
		t.Fatal(err)
	}
	tm.SendMessageToAgent("dual-agent", "task", map[string]any{"n": 1})
	// Note: real-time pushes for the same agentID are delivered to only one of the
	// connections (getConnByAgent returns a single connection), so we do not consume
	// push frames here and only assert the state survives the old connection's cleanup.

	// Old connection closes: conn2 still holds the same agentID → no cleanup
	conn1.Close()
	waitForCond(t, 2*time.Second, func() bool {
		registered, unregistered, _, _ := registry.snapshot()
		return len(registered) >= 2 && len(unregistered) >= 1
	}, "old connection should be unregistered")
	if members, err := tm.GetMemberAgents(team.TeamID); err != nil || len(members) != 2 {
		t.Fatalf("membership must survive old-conn disconnect, got %v err=%v", members, err)
	}
	if !hasBufferedType(tm, "dual-agent", "task") {
		t.Error("buffered messages must survive old-conn disconnect")
	}

	// New connection closes too: only now cleanup happens
	conn2.Close()
	waitForCond(t, 2*time.Second, func() bool {
		members, err := tm.GetMemberAgents(team.TeamID)
		return err == nil && len(members) == 1
	}, "membership should be cleaned once all conns are gone")
}

// ---------- Defensive branches ----------

// status_report sent to an unknown team → GetMemberAgents fails and returns silently; when
// teamMgr is nil it also returns directly. The connection stays usable in both defensive paths.
func TestTeamStatusReportUnknownTeamNoop(t *testing.T) {
	registry := newRecordingRegistry()
	listener, addr := startTestListener(t, registry, &recordingBroadcaster{})
	conn := dialAndRegister(t, addr, "sr-unknown-agent")

	sendMessage(t, conn, Notify, 0, map[string]any{
		"type": "team.status_report", "teamId": "team_404", "memberId": "x",
		"status": map[string]any{"hp": 1},
	})

	// Defensive path with teamMgr nil
	listener.SetTeamManager(nil)
	sendMessage(t, conn, Notify, 0, map[string]any{
		"type": "team.status_report", "teamId": "team_404", "memberId": "x",
	})

	// Connection still alive: PING → PONG
	conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	writeMessageHeader(t, conn, 4, Notify, 0)
	if _, err := conn.Write([]byte("PING")); err != nil {
		t.Fatalf("write ping: %v", err)
	}
	frame := readFrame(t, conn)
	if string(frame.body) != "PONG" {
		t.Fatalf("expected PONG after unknown-team status_report, got %q", string(frame.body))
	}
}

// After SetTeamManager(nil), receiving team.leave must not nil-panic (nil-check early regression), and the connection stays usable.
func TestTeamLeaveWithNilTeamManagerNoPanic(t *testing.T) {
	registry := newRecordingRegistry()
	listener, addr := startTestListener(t, registry, &recordingBroadcaster{})
	conn := dialAndRegister(t, addr, "nil-tm-agent")

	listener.SetTeamManager(nil)

	sendMessage(t, conn, Notify, 0, map[string]any{
		"type": "team.leave", "teamId": "team_1", "memberId": "x",
	})

	// Connection still alive: PING → PONG
	conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	writeMessageHeader(t, conn, 4, Notify, 0)
	if _, err := conn.Write([]byte("PING")); err != nil {
		t.Fatalf("write ping: %v", err)
	}
	frame := readFrame(t, conn)
	if string(frame.body) != "PONG" {
		t.Fatalf("expected PONG after nil teamMgr leave, got %q", string(frame.body))
	}
}

// ---------- Byte-order detection (pure-function two branches) ----------

func TestDetermineByteOrder(t *testing.T) {
	if determineByteOrder(true) != binary.LittleEndian {
		t.Error("little-endian host should select binary.LittleEndian")
	}
	if determineByteOrder(false) != binary.BigEndian {
		t.Error("big-endian host should select binary.BigEndian")
	}
	// Package-level listenerEndian must match the host's actual byte order
	if hostIsLittleEndian() && listenerEndian != binary.LittleEndian {
		t.Error("listenerEndian should follow host byte order")
	}
	if !hostIsLittleEndian() && listenerEndian != binary.BigEndian {
		t.Error("listenerEndian should follow host byte order")
	}
}

// Compile-time reference to the net package, keeping the import surface consistent with the existing test files (readFrame/writeMessageHeader dependency).
var _ net.Conn = (net.Conn)(nil)
