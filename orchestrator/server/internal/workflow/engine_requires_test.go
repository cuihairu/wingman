package workflow

import (
	"strings"
	"testing"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
)

// selectAgent filters by platform: legacy desktop agents that never reported a
// platform normalize to desktop and take part in matching; android nodes are
// only selected when android is required.
func TestSelectAgentRequiresPlatform(t *testing.T) {
	e, reg, _ := newTestEngine(t)
	registerAgent(reg, "desk-a", &mockConn{}) // no platform -> desktop
	registerAgent(reg, "android-b", &mockConn{})
	reg.UpdatePlatform("android-b", "android")

	_, id, err := e.selectAgent(nil, &models.StepRequirements{Platform: "android"})
	if err != nil || id != "android-b" {
		t.Fatalf("android required: got id=%s err=%v, want android-b", id, err)
	}

	_, id, err = e.selectAgent(nil, &models.StepRequirements{Platform: "desktop"})
	if err != nil || id != "desk-a" {
		t.Fatalf("desktop required: got id=%s err=%v, want desk-a", id, err)
	}
}

// selectAgent filters by capabilities: every required capability must hit;
// agents missing any are dropped.
func TestSelectAgentRequiresCapabilities(t *testing.T) {
	e, reg, _ := newTestEngine(t)
	registerAgent(reg, "a1", &mockConn{})
	reg.UpdateCapabilities("a1", []string{"screen.capture"})
	registerAgent(reg, "a2", &mockConn{})
	reg.UpdateCapabilities("a2", []string{"screen.capture", "input.touch"})

	_, id, err := e.selectAgent(nil, &models.StepRequirements{Capabilities: []string{"screen.capture"}})
	if err != nil {
		t.Fatalf("screen.capture: %v", err)
	}
	if id != "a1" && id != "a2" {
		t.Fatalf("screen.capture candidates wrong: %s", id)
	}

	_, id, err = e.selectAgent(nil, &models.StepRequirements{Capabilities: []string{"input.touch"}})
	if err != nil || id != "a2" {
		t.Fatalf("input.touch: got id=%s err=%v, want a2", id, err)
	}
}

// Combined platform + capabilities filtering; empty requirement fields impose no restriction.
func TestSelectAgentRequiresCombinedAndEmpty(t *testing.T) {
	e, reg, _ := newTestEngine(t)
	registerAgent(reg, "android-cap", &mockConn{})
	reg.UpdatePlatform("android-cap", "android")
	reg.UpdateCapabilities("android-cap", []string{"screen.capture"})
	registerAgent(reg, "desk-cap", &mockConn{})
	reg.UpdateCapabilities("desk-cap", []string{"screen.capture"})

	req := &models.StepRequirements{Platform: "android", Capabilities: []string{"screen.capture"}}
	_, id, err := e.selectAgent(nil, req)
	if err != nil || id != "android-cap" {
		t.Fatalf("combined: got id=%s err=%v, want android-cap", id, err)
	}

	// Empty requirements = unrestricted (equivalent to requires=nil)
	_, id1, err1 := e.selectAgent(nil, &models.StepRequirements{})
	if err1 != nil || id1 == "" {
		t.Fatalf("empty requires should match anyone, got id=%s err=%v", id1, err1)
	}
}

// Diagnostic error when no candidate remains: the legacy no-requirements message
// is preserved; with requirements present, online nodes and missing items are listed.
func TestSelectAgentRequiresNoCandidateError(t *testing.T) {
	// Online but missing capability
	e, reg, _ := newTestEngine(t)
	registerAgent(reg, "a1", &mockConn{})
	reg.UpdateCapabilities("a1", []string{"screen.capture"})
	registerAgent(reg, "a2", &mockConn{}) // no capabilities

	_, _, err := e.selectAgent(nil, &models.StepRequirements{Capabilities: []string{"ocr"}})
	if err == nil || !strings.Contains(err.Error(), "ocr") || !strings.Contains(err.Error(), "satisfies") {
		t.Fatalf("error should list missing capability, got %v", err)
	}
	if !strings.Contains(err.Error(), "a1") || !strings.Contains(err.Error(), "a2") {
		t.Errorf("error should list online agents, got %v", err)
	}

	// A missing platform is called out in the error
	_, _, err = e.selectAgent(nil, &models.StepRequirements{Platform: "ios", Capabilities: []string{"ocr"}})
	if err == nil || !strings.Contains(err.Error(), "platform=\"ios\"") {
		t.Fatalf("error should surface platform requirement, got %v", err)
	}

	// No online agent -> "none"
	e2, _, _ := newTestEngine(t)
	_, _, err = e2.selectAgent(nil, &models.StepRequirements{Platform: "android"})
	if err == nil || !strings.Contains(err.Error(), "none") {
		t.Fatalf("empty online should be explicit, got %v", err)
	}

	// With no requirements the legacy message is preserved
	_, _, err = e2.selectAgent(nil, nil)
	if err == nil || err.Error() != "no available agent" {
		t.Fatalf("legacy no-requires message lost: %v", err)
	}
	_, _, err = e2.selectAgent([]string{"ghost"}, nil)
	if err == nil || !strings.Contains(err.Error(), "agent not connected: [ghost]") {
		t.Fatalf("legacy preferred message lost: %v", err)
	}
}

// When both workers and requires are given: filter by requires first, then apply workers to the survivors.
func TestSelectAgentPreferredThenRequires(t *testing.T) {
	e, reg, _ := newTestEngine(t)
	registerAgent(reg, "android-a", &mockConn{})
	reg.UpdatePlatform("android-a", "android")
	reg.UpdateCapabilities("android-a", []string{"screen.capture"})
	registerAgent(reg, "desk-b", &mockConn{})
	reg.UpdateCapabilities("desk-b", []string{"screen.capture"})

	req := &models.StepRequirements{Platform: "android"}
	_, id, err := e.selectAgent([]string{"android-a", "desk-b"}, req)
	if err != nil || id != "android-a" {
		t.Fatalf("preferred+requires: got id=%s err=%v, want android-a", id, err)
	}

	// preferred lists only a desktop node + android requirement -> no candidate, error names the gap
	_, _, err = e.selectAgent([]string{"desk-b"}, req)
	if err == nil || !strings.Contains(err.Error(), "missing platform=android") {
		t.Fatalf("mismatch should be diagnosed, got %v", err)
	}
}
