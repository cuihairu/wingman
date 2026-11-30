package integration

import (
	"testing"
	"time"
)

// TestAgentLifecycleRegisterHeartbeatTimeout covers the full lifecycle:
// register -> online broadcast -> heartbeat with resources -> PING/PONG -> sustained
// heartbeats stay online -> stop heartbeats -> timeout offline broadcast -> heartbeat
// recovers -> connection drops -> unregister broadcast.
func TestAgentLifecycleRegisterHeartbeatTimeout(t *testing.T) {
	env := newTestEnv(t)
	admin := env.login(t, "admin")
	dash := newDashClient(t, env.httpSrv.URL, admin)

	// Shorten the heartbeat timeout window (the default 90s is not test-friendly)
	env.registry.SetHeartbeatTimeout(250 * time.Millisecond)

	a := newSimAgent(t, env.agentAddr, "it-agent-1", "it-host-1", nil)

	// 1) After the register ack: agent list shows online + dashboard receives the connected broadcast
	env.waitForAgentStatus(t, admin, "it-agent-1", "online")
	dash.waitForAgentEvent(3*time.Second, "connected", func(d map[string]any) bool {
		return d["agentId"] == "it-agent-1" && d["hostname"] == "it-host-1"
	})

	// 2) Heartbeat carries resources -> status busy, resources visible, status_changed broadcast
	a.heartbeat("busy", map[string]any{
		"cpu":    map[string]any{"usage": 42.5, "cores": 8, "model": "test-cpu"},
		"memory": map[string]any{"total": 16000000000, "usage": 55.0},
	})
	var busyData map[string]any
	waitUntil(t, 3*time.Second, "agent status becomes busy after heartbeat with resources visible", func() bool {
		busyData = env.getAgentJSON(t, admin, "it-agent-1")
		if busyData["status"] != "busy" {
			return false
		}
		resources, _ := busyData["resources"].(map[string]any)
		if resources == nil {
			return false
		}
		cpu, _ := resources["cpu"].(map[string]any)
		return cpu != nil && cpu["usage"] == 42.5
	})
	dash.waitForAgentEvent(3*time.Second, "status_changed", func(d map[string]any) bool {
		return d["agentId"] == "it-agent-1" && d["status"] == "busy"
	})

	// 3) PING keepalive -> server replies PONG
	a.ping()
	a.waitForNotify(t, "PONG", 2*time.Second)

	// 4) Repeatedly trigger timeout checks while heartbeats continue -> should stay online (heartbeats refresh LastSeen)
	deadline := time.Now().Add(600 * time.Millisecond)
	for time.Now().Before(deadline) {
		a.heartbeat("busy", nil)
		time.Sleep(100 * time.Millisecond)
		env.registry.CheckHeartbeatsNow()
	}
	if data := env.getAgentJSON(t, admin, "it-agent-1"); data["status"] != "busy" {
		t.Fatalf("should not go offline while heartbeats continue, got status=%v", data["status"])
	}

	// 5) Stop heartbeats -> past the threshold -> offline + disconnected(reason=heartbeat_timeout) broadcast
	time.Sleep(400 * time.Millisecond)
	env.registry.CheckHeartbeatsNow()
	env.waitForAgentStatus(t, admin, "it-agent-1", "offline")
	dash.waitForAgentEvent(3*time.Second, "disconnected", func(d map[string]any) bool {
		return d["agentId"] == "it-agent-1" && d["reason"] == "heartbeat_timeout"
	})

	// 6) Heartbeat resumes -> back online (registry keeps the entry, status climbs back)
	a.heartbeat("online", nil)
	env.waitForAgentStatus(t, admin, "it-agent-1", "online")
	dash.waitForAgentEvent(3*time.Second, "status_changed", func(d map[string]any) bool {
		return d["agentId"] == "it-agent-1" && d["status"] == "online"
	})

	// 7) TCP connection drops -> server Unregister -> offline + disconnected broadcast (no reason)
	a.close()
	env.waitForAgentStatus(t, admin, "it-agent-1", "offline")
	dash.waitForAgentEvent(3*time.Second, "disconnected", func(d map[string]any) bool {
		return d["agentId"] == "it-agent-1" && d["reason"] == nil
	})
}
