package workflow

import (
	"testing"
)

// selectAgent's load comparison branch depends on the map iteration order of
// registry.List(); a single run may never hit "load < bestLoad". Iterating many
// times ensures a permutation where candidates[0] is busier than a later
// candidate, so the comparison-hit branch is covered.
func TestSelectAgentLoadComparisonBranch(t *testing.T) {
	e, reg, _ := newTestEngine(t)
	registerAgent(reg, "load-a", &mockConn{})
	registerAgent(reg, "load-b", &mockConn{})

	for i := 0; i < 32; i++ {
		e.mu.Lock()
		e.inflight = map[string]int{"load-a": 1, "load-b": 0}
		e.mu.Unlock()

		_, id, err := e.selectAgent(nil, nil)
		if err != nil {
			t.Fatalf("selectAgent: %v", err)
		}
		if id != "load-b" {
			t.Fatalf("expected least-busy agent load-b, got %s", id)
		}
	}

	// Clear inflight so other cases are not affected
	e.mu.Lock()
	e.inflight = map[string]int{}
	e.mu.Unlock()
}
