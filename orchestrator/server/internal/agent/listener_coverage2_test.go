package agent

import (
	"strings"
	"testing"
	"time"
)

// SendCommand JSON marshalling failure branch: payload contains a non-serializable type.
func TestSendCommandMarshalFailure(t *testing.T) {
	registry := newRecordingRegistry()
	listener, addr := startTestListener(t, registry, &recordingBroadcaster{})
	conn := dialAndRegister(t, addr, "marshal-agent")
	_ = conn

	ac := findAgentConn(t, listener, "marshal-agent")
	_, err := ac.SendCommand("bad.command", map[string]any{"fn": func() {}})
	if err == nil {
		t.Fatal("marshalling func value should fail")
	}
}

// SendCommand write failure branch: writing on a closed connection errors.
func TestSendCommandWriteFailure(t *testing.T) {
	registry := newRecordingRegistry()
	listener, addr := startTestListener(t, registry, &recordingBroadcaster{})
	conn := dialAndRegister(t, addr, "write-agent")
	ac := findAgentConn(t, listener, "write-agent")

	conn.Close()
	time.Sleep(100 * time.Millisecond)

	done := make(chan error, 1)
	go func() {
		_, err := ac.SendCommand("some.command", nil)
		done <- err
	}()
	select {
	case err := <-done:
		if err == nil {
			t.Fatal("write on closed conn should fail")
		}
	case <-time.After(3 * time.Second):
		t.Fatal("SendCommand did not return on write failure")
	}
}

// readLoop defer: pending commands should receive the "connection closed" error when the connection drops.
func TestReadLoopFailsPendingOnDisconnect(t *testing.T) {
	registry := newRecordingRegistry()
	listener, addr := startTestListener(t, registry, &recordingBroadcaster{})
	conn := dialAndRegister(t, addr, "pending-agent")
	ac := findAgentConn(t, listener, "pending-agent")

	done := make(chan error, 1)
	go func() {
		_, err := ac.SendCommand("never.responds", nil)
		done <- err
	}()

	// Disconnect the client once the command is pending
	time.Sleep(150 * time.Millisecond)
	conn.Close()

	select {
	case err := <-done:
		if err == nil || !strings.Contains(err.Error(), "connection closed") {
			t.Fatalf("expected connection closed error, got %v", err)
		}
	case <-time.After(3 * time.Second):
		t.Fatal("pending command did not fail on disconnect")
	}
}

// readLoop body read failure branch: header-declared length exceeds what was actually sent.
func TestReadLoopTruncatedBody(t *testing.T) {
	registry := newRecordingRegistry()
	_, addr := startTestListener(t, registry, &recordingBroadcaster{})
	conn := dialAndRegister(t, addr, "truncate-agent")

	// Declare a 16-byte body but write only 4 bytes, then close
	writeMessageHeader(t, conn, 16, Notify, 0)
	if _, err := conn.Write([]byte("abcd")); err != nil {
		t.Fatalf("partial write: %v", err)
	}
	conn.Close()
	time.Sleep(150 * time.Millisecond) // server-side ReadFull errors and cleans up
}

// handleInboxReport failure logging branch: report for an unknown message ID.
func TestInboxReportUnknownMessageLogsError(t *testing.T) {
	registry := newRecordingRegistry()
	listener, addr := startTestListener(t, registry, &recordingBroadcaster{})
	conn := dialAndRegister(t, addr, "report-err-agent")
	tm := listener.GetTeamManager()

	sendMessage(t, conn, Notify, 0, map[string]any{
		"type": "inbox.report", "agentId": "report-err-agent", "msgId": "msg_nonexistent",
		"result": map[string]any{"ok": true},
	})
	waitForCond(t, time.Second, func() bool {
		return len(tm.GetMessages("report-err-agent", 10)) == 0
	}, "unknown report should not create messages")
}

// GetVoteInfo: snapshot path including cast-vote responses.
func TestGetVoteInfoWithResponses(t *testing.T) {
	tm := NewTeamManager()
	team := tm.CreateTeam("leader", "agent-leader")
	if err := tm.JoinTeam(team.TeamID, "m1", "agent-m1"); err != nil {
		t.Fatal(err)
	}
	vote, err := tm.CreateVote(team.TeamID, "leader", "partial?", time.Minute)
	if err != nil {
		t.Fatal(err)
	}
	// Cast a single vote (not everyone) -> vote stays alive
	if err := tm.CastVote(vote.VoteID, "leader", "yes"); err != nil {
		t.Fatal(err)
	}

	info, err := tm.GetVoteInfo(vote.VoteID)
	if err != nil {
		t.Fatal(err)
	}
	responses, _ := info["responses"].(map[string]string)
	if responses["leader"] != "yes" {
		t.Errorf("expected leader response in snapshot, got %v", responses)
	}
}
