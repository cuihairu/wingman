package models

import (
	"encoding/json"
	"time"

	"gorm.io/gorm"
)

// Workflow workflow model
type Workflow struct {
	gorm.Model
	Name        string     `gorm:"not null" json:"name"`
	Description string     `json:"description"`
	Status      string     `gorm:"default:pending" json:"status"` // pending/running/completed/failed/cancelled
	StepsJSON   string     `gorm:"type:text;column:steps_json" json:"-"`
	ContextJSON string     `gorm:"type:text;column:context_json" json:"-"`
	StartTime   *time.Time `json:"startTime"`
	EndTime     *time.Time `json:"endTime"`
}

// TableName table name
func (Workflow) TableName() string { return "workflows" }

// GetSteps parse steps
func (w *Workflow) GetSteps() []WorkflowStep {
	if w.StepsJSON == "" {
		return nil
	}
	var steps []WorkflowStep
	json.Unmarshal([]byte(w.StepsJSON), &steps)
	return steps
}

// SetSteps serialize steps
func (w *Workflow) SetSteps(steps []WorkflowStep) error {
	data, err := json.Marshal(steps)
	if err != nil {
		return err
	}
	w.StepsJSON = string(data)
	return nil
}

// GetContext parse shared context
func (w *Workflow) GetContext() map[string]interface{} {
	if w.ContextJSON == "" {
		return nil
	}
	var ctx map[string]interface{}
	json.Unmarshal([]byte(w.ContextJSON), &ctx)
	return ctx
}

// SetContext serialize shared context
func (w *Workflow) SetContext(ctx map[string]interface{}) error {
	data, err := json.Marshal(ctx)
	if err != nil {
		return err
	}
	w.ContextJSON = string(data)
	return nil
}

// StepRequirements requirements a step places on its execution node (ADR: Capability System).
// When both are given, candidates are first filtered by Requires, then the Workers
// constraint is applied to the remaining candidates (a miss fails the step and lists the candidates).
type StepRequirements struct {
	// Platform the platform identifier the step requires (android/desktop/...); empty = unrestricted.
	Platform string `json:"platform"`
	// Capabilities all capabilities the node must have; empty = unrestricted.
	Capabilities []string `json:"capabilities"`
}

// WorkflowStep workflow step
type WorkflowStep struct {
	ID                  string                 `json:"id"`
	Name                string                 `json:"name"`
	Type                string                 `json:"type"` // step type: script (default)/wait/condition/screenshot
	Script              string                 `json:"script"`
	Workers             []string               `json:"workers"`
	DependsOn           []string               `json:"dependsOn"`
	TimeoutSeconds      int                    `json:"timeoutSeconds"`
	Parameters          map[string]interface{} `json:"parameters"`
	MaxRetries          int                    `json:"maxRetries"`          // retry count on failure (0 = no retry)
	RetryBackoffSeconds int                    `json:"retryBackoffSeconds"` // retry backoff base (seconds, default 2, doubles exponentially)
	Requires            *StepRequirements      `json:"requires"`
}

// StepStatus step execution status
type StepStatus struct {
	gorm.Model
	WorkflowID uint       `gorm:"index" json:"workflowId"`
	StepID     string     `gorm:"index" json:"stepId"`
	Name       string     `json:"name"`
	Status     string     `gorm:"default:pending" json:"status"` // pending/running/completed/failed/skipped
	WorkerID   string     `json:"workerId"`
	Message    string     `json:"message"`
	StartTime  *time.Time `json:"startTime"`
	EndTime    *time.Time `json:"endTime"`
}

// TableName table name
func (StepStatus) TableName() string { return "step_statuses" }
