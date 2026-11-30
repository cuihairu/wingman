package workflow

import (
	"fmt"
	"strings"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
)

// reserveAgent increments the agent's in-flight step count
func (e *Engine) reserveAgent(id string) {
	e.mu.Lock()
	e.inflight[id]++
	e.mu.Unlock()
}

// releaseAgent decrements the agent's in-flight step count
func (e *Engine) releaseAgent(id string) {
	e.mu.Lock()
	if e.inflight[id] > 0 {
		e.inflight[id]--
	}
	e.mu.Unlock()
}

func (e *Engine) inflightFor(id string) int {
	e.mu.RLock()
	defer e.mu.RUnlock()
	return e.inflight[id]
}

// selectAgent picks an agent to execute a step.
// When workers are explicitly specified, it picks the least-loaded one among
// the available workers; otherwise it picks the least-loaded one among all
// online agents.
// When requires is non-empty, candidates are first filtered by the declared
// requirements (ADR: Capability System): platform normalization (empty means
// desktop, consistent with registry.ToJSON) must match and all capabilities
// must hit.
// When no candidate remains, the error lists the online nodes and what each
// one is missing, to ease troubleshooting.
// Returns (conn, agentID). Returns an error when no agent is available.
func (e *Engine) selectAgent(preferred []string, requires *models.StepRequirements) (agent.AgentConn, string, error) {
	agents := e.registry.List()

	var candidates, online []*agent.AgentInfo
	want := make(map[string]bool, len(preferred))
	for _, w := range preferred {
		want[w] = true
	}
	for _, a := range agents {
		if a.Client == nil || a.Status == agent.StatusOffline {
			continue
		}
		online = append(online, a)
		if len(preferred) > 0 && !want[a.AgentID] {
			continue
		}
		if requires != nil && missingRequirement(a, requires) != "" {
			continue
		}
		candidates = append(candidates, a)
	}
	if len(candidates) == 0 {
		return nil, "", e.noCandidateError(preferred, requires, online)
	}

	// Pick the least-loaded agent; on ties prefer the earlier one in list order (stable)
	best := candidates[0]
	bestLoad := e.inflightFor(best.AgentID)
	for _, a := range candidates[1:] {
		load := e.inflightFor(a.AgentID)
		if load < bestLoad {
			best = a
			bestLoad = load
		}
	}
	return best.Client, best.AgentID, nil
}

// missingRequirement describes the part of the step requirements the node
// fails to satisfy (empty string = satisfied).
// An empty platform is treated as desktop (legacy desktop agents do not report
// it, see docs/android-agent-design.md §3.3);
// Capabilities must all hit (the requirements themselves must come from the
// vocabulary, see the capabilities.go comments).
func missingRequirement(a *agent.AgentInfo, req *models.StepRequirements) string {
	missing := make([]string, 0, len(req.Capabilities)+1)
	if req.Platform != "" {
		plat := a.Platform
		if plat == "" {
			plat = "desktop"
		}
		if plat != req.Platform {
			missing = append(missing, "platform="+req.Platform)
		}
	}
	if len(req.Capabilities) > 0 {
		have := make(map[string]bool, len(a.Capabilities))
		for _, c := range a.Capabilities {
			have[c] = true
		}
		for _, c := range req.Capabilities {
			if !have[c] {
				missing = append(missing, c)
			}
		}
	}
	return strings.Join(missing, ", ")
}

// noCandidateError builds the diagnostic error for when no candidate is
// available: when requires has no requirements it keeps the existing message
// text (asserted by tests), otherwise it lists the online nodes and what each
// one is missing.
func (e *Engine) noCandidateError(preferred []string, requires *models.StepRequirements, online []*agent.AgentInfo) error {
	if requires == nil {
		if len(preferred) > 0 {
			return fmt.Errorf("agent not connected: %v", preferred)
		}
		return fmt.Errorf("no available agent")
	}
	detail := make([]string, 0, len(online))
	for _, a := range online {
		name := a.AgentID
		if miss := missingRequirement(a, requires); miss != "" {
			name += "(missing " + miss + ")"
		}
		detail = append(detail, name)
	}
	if len(detail) == 0 {
		detail = []string{"none"}
	}
	return fmt.Errorf("no agent satisfies platform=%q capabilities=%v; online: %s",
		requires.Platform, requires.Capabilities, strings.Join(detail, ", "))
}
