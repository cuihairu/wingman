package models

import (
	"encoding/json"
	"time"

	"gorm.io/gorm"
)

// ExecutionStatus execution state machine (ADR: Execution as the Platform Core Object):
// pending → queued → running → {succeeded | failed | cancelled | timeout | lost}
// The v1 server-side synchronous path does not persist the pending/queued intermediate states; it goes straight to running.
type ExecutionStatus string

const (
	ExecutionPending   ExecutionStatus = "pending"
	ExecutionQueued    ExecutionStatus = "queued"
	ExecutionRunning   ExecutionStatus = "running"
	ExecutionSucceeded ExecutionStatus = "succeeded"
	ExecutionFailed    ExecutionStatus = "failed"
	ExecutionCancelled ExecutionStatus = "cancelled"
	ExecutionTimeout   ExecutionStatus = "timeout"
	ExecutionLost      ExecutionStatus = "lost"
)

// Execution the platform's core execution object: it unifies run_script / batch / workflow steps into a
// single record addressed by executionId, which serves as the mount point for Logs / Artifacts / Audit.
// The server is the single source of truth; runtime reports back via command.result / event.script_log.
//
// v1 wiring scope: single-shot run_script (handlers.ScriptHandler.HandleRun) is created before
// dispatch and lands its terminal state once the command finishes; the workflow engine's StepStatus and the internal
// Execution are pre-existing parallel records — no new execution-form features may be added before they converge onto this model.
type Execution struct {
	gorm.Model
	ExecutionID string `gorm:"uniqueIndex;not null" json:"executionId"`
	WorkflowID  uint   `json:"workflowId"` // 0 = direct dispatch, not a workflow step
	StepID      string `json:"stepId"`
	AgentID     string `gorm:"index" json:"agentId"`
	ScriptPath  string `json:"scriptPath"`
	// ScriptSha256 version fingerprint of the content of the script this run executed (content is the version, reconcilable)
	ScriptSha256 string          `gorm:"size:64" json:"scriptSha256"`
	Status       ExecutionStatus `gorm:"default:queued;index" json:"status"`
	StartedAt    *time.Time      `json:"startedAt"`
	FinishedAt   *time.Time      `json:"finishedAt"`
	TimeoutSec   int             `json:"timeoutSec"`
	// Result JSON text: on success the command result data summary, on failure the error message.
	Result string `gorm:"type:text" json:"-"`
	// Artifacts JSON array text (references to execution artifacts, reserved in v1, always an empty array).
	Artifacts string `gorm:"type:text" json:"-"`
}

// TableName table name
func (Execution) TableName() string { return "executions" }

// ExecutionView external view (expands the Result/Artifacts JSON, hides the raw text columns).
type ExecutionView struct {
	ID           uint            `json:"id"`
	ExecutionID  string          `json:"executionId"`
	WorkflowID   uint            `json:"workflowId"`
	StepID       string          `json:"stepId"`
	AgentID      string          `json:"agentId"`
	ScriptPath   string          `json:"scriptPath"`
	ScriptSha256 string          `json:"scriptSha256"`
	Status       ExecutionStatus `json:"status"`
	StartedAt    string          `json:"startedAt"`
	FinishedAt   string          `json:"finishedAt"`
	TimeoutSec   int             `json:"timeoutSec"`
	Result       any             `json:"result"`
	Artifacts    []string        `json:"artifacts"`
	CreatedAt    string          `json:"createdAt"`
}

// ToView produces the redacted view.
func (e Execution) ToView() ExecutionView {
	fmtTime := func(t *time.Time) string {
		if t == nil || t.IsZero() {
			return ""
		}
		return t.Format("2006-01-02 15:04:05")
	}
	v := ExecutionView{
		ID:           e.ID,
		ExecutionID:  e.ExecutionID,
		WorkflowID:   e.WorkflowID,
		StepID:       e.StepID,
		AgentID:      e.AgentID,
		ScriptPath:   e.ScriptPath,
		ScriptSha256: e.ScriptSha256,
		Status:       e.Status,
		StartedAt:    fmtTime(e.StartedAt),
		FinishedAt:   fmtTime(e.FinishedAt),
		TimeoutSec:   e.TimeoutSec,
		Artifacts:    []string{},
		CreatedAt:    fmtTime(&e.CreatedAt),
	}
	if e.Result != "" {
		var r any
		if json.Unmarshal([]byte(e.Result), &r) == nil {
			v.Result = r
		} else {
			v.Result = e.Result
		}
	}
	if e.Artifacts != "" {
		var arts []string
		if json.Unmarshal([]byte(e.Artifacts), &arts) == nil {
			v.Artifacts = arts
		}
	}
	return v
}
