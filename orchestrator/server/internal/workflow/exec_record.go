package workflow

import (
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
)

// Step-level Execution records (ADR: Execution as the Platform Core Object).
// They coexist with the parallel StepStatus records (kept until consolidated).
// Execution rows carry WorkflowID/StepID/AgentID attachments and are the mount
// point for logs/audit/Artifacts. DB IO is serialized by the caller (the
// step-execution goroutine), so no extra locking is needed.

// newExecutionID generates a globally unique execution ID (hex of 16 random bytes; collision probability is negligible).
func newExecutionID() string {
	buf := make([]byte, 16)
	if _, err := rand.Read(buf); err != nil {
		return fmt.Sprintf("exec_%d", time.Now().UnixNano())
	}
	return hex.EncodeToString(buf)
}

// finishStepExecution writes the terminal step-level Execution state
// (succeeded/failed/cancelled/timeout), with Result as a JSON summary.
// When the record does not exist (Create failed and left an empty id), the
// Where clause silently skips.
func (e *Engine) finishStepExecution(id uint, status models.ExecutionStatus, errText string) {
	if id == 0 {
		return
	}
	now := time.Now()
	result := map[string]any{"status": string(status)}
	if errText != "" {
		result["error"] = errText
	}
	buf, _ := json.Marshal(result)
	e.db.Model(&models.Execution{}).Where("id = ?", id).Updates(map[string]any{
		"status":      string(status),
		"finished_at": &now,
		"result":      string(buf),
	})
}
