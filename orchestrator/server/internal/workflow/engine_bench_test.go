package workflow

import (
	"fmt"
	"testing"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
)

// benchConn is a minimal AgentConn that only satisfies selectAgent registration
// (it does not actually execute scripts).
type benchConn struct{}

func (benchConn) SendCommand(string, map[string]any) (map[string]any, error) {
	return map[string]any{"success": true}, nil
}
func (benchConn) SendCommandWithTimeout(string, map[string]any, time.Duration) (map[string]any, error) {
	return map[string]any{"success": true}, nil
}

// BenchmarkDetectCycle runs cycle detection on a large DAG (50-node chain + 50-node fan-out).
func BenchmarkDetectCycle(b *testing.B) {
	e, _, _ := newTestEngine(b)
	steps := make([]models.WorkflowStep, 0, 100)
	// 50-node linear chain
	for i := 0; i < 50; i++ {
		s := models.WorkflowStep{ID: fmt.Sprintf("n%d", i), Script: "s.lua"}
		if i > 0 {
			s.DependsOn = []string{fmt.Sprintf("n%d", i-1)}
		}
		steps = append(steps, s)
	}
	// 50-node fan-out, all depending on n49
	for i := 0; i < 50; i++ {
		steps = append(steps, models.WorkflowStep{
			ID: fmt.Sprintf("b%d", i), Script: "s.lua", DependsOn: []string{"n49"},
		})
	}
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		if err := e.detectCycle(steps); err != nil {
			b.Fatalf("detect cycle: %v", err)
		}
	}
}

// BenchmarkSelectAgent runs load-balanced selection across 20 agents (picks the least inflight).
func BenchmarkSelectAgent(b *testing.B) {
	e, reg, _ := newTestEngine(b)
	for i := 0; i < 20; i++ {
		id := fmt.Sprintf("agent-%d", i)
		reg.Register(id, "h", "10.0.0.1", benchConn{})
	}
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		if _, _, err := e.selectAgent(nil, nil); err != nil {
			b.Fatalf("select agent: %v", err)
		}
	}
}
