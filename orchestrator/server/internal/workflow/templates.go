package workflow

import "github.com/cuihaitao/wingman/orchestrator/server/internal/models"

// WorkflowTemplate is a workflow template (a predefined skeleton, for the dashboard to create with one click and customize)
type WorkflowTemplate struct {
	ID          string                `json:"id"`
	Name        string                `json:"name"`
	Description string                `json:"description"`
	Category    string                `json:"category"`
	Steps       []models.WorkflowStep `json:"steps"`
}

// BuiltinTemplates is the catalog of builtin templates.
//
// Script in a template is a placeholder path (the user must replace it with a real script); an
// empty Workers field means the workers are assigned automatically by load balancing. The set
// demonstrates typical topologies: single step, parallel, sequential pipeline, fan-out + reduce,
// and shows retry/timeout configuration.
func BuiltinTemplates() []WorkflowTemplate {
	return []WorkflowTemplate{
		{
			ID:          "screenshot-monitor",
			Name:        "Screenshot monitor loop",
			Description: "A single agent takes periodic screenshots and runs detection, suitable for simple monitoring tasks",
			Category:    "monitor",
			Steps: []models.WorkflowStep{
				{
					ID: "monitor", Name: "Screenshot monitor", Script: "monitor.lua",
					TimeoutSeconds: 300,
				},
			},
		},
		{
			ID:          "parallel-collect",
			Name:        "Parallel collection",
			Description: "Multiple independent steps run in parallel, spread across agents to maximize throughput",
			Category:    "collect",
			Steps: []models.WorkflowStep{
				{ID: "collect-a", Name: "Collect A", Script: "collect.lua", TimeoutSeconds: 120, Parameters: map[string]any{"region": "a"}},
				{ID: "collect-b", Name: "Collect B", Script: "collect.lua", TimeoutSeconds: 120, Parameters: map[string]any{"region": "b"}},
				{ID: "collect-c", Name: "Collect C", Script: "collect.lua", TimeoutSeconds: 120, Parameters: map[string]any{"region": "c"}},
			},
		},
		{
			ID:          "sequential-pipeline",
			Name:        "Sequential pipeline",
			Description: "Runs in dependency order: prepare → process → finalize, with automatic retries on failure",
			Category:    "pipeline",
			Steps: []models.WorkflowStep{
				{ID: "prepare", Name: "Prepare", Script: "prepare.lua", TimeoutSeconds: 60},
				{ID: "process", Name: "Process", Script: "process.lua", DependsOn: []string{"prepare"}, TimeoutSeconds: 180, MaxRetries: 2, RetryBackoffSeconds: 5},
				{ID: "finalize", Name: "Finalize", Script: "finalize.lua", DependsOn: []string{"process"}, TimeoutSeconds: 60},
			},
		},
		{
			ID:          "fanout-reduce",
			Name:        "Fan-out / reduce",
			Description: "Fan-out to parallel collection paths, then reduce once all complete",
			Category:    "pipeline",
			Steps: []models.WorkflowStep{
				{ID: "w1", Name: "Worker 1", Script: "collect.lua", TimeoutSeconds: 120, Parameters: map[string]any{"index": 1}},
				{ID: "w2", Name: "Worker 2", Script: "collect.lua", TimeoutSeconds: 120, Parameters: map[string]any{"index": 2}},
				{ID: "w3", Name: "Worker 3", Script: "collect.lua", TimeoutSeconds: 120, Parameters: map[string]any{"index": 3}},
				{ID: "reduce", Name: "Reduce", Script: "reduce.lua", DependsOn: []string{"w1", "w2", "w3"}, TimeoutSeconds: 90},
			},
		},
		{
			ID:          "paced-pipeline",
			Name:        "Paced pipeline",
			Description: "Demonstrates the wait step type: collect → wait for cooldown → process, controlling pacing without a script",
			Category:    "pipeline",
			Steps: []models.WorkflowStep{
				{ID: "collect", Name: "Collect", Script: "collect.lua", TimeoutSeconds: 120},
				{ID: "cooldown", Name: "Cooldown wait", Type: "wait", DependsOn: []string{"collect"}, TimeoutSeconds: 30},
				{ID: "process", Name: "Process", Script: "process.lua", DependsOn: []string{"cooldown"}, TimeoutSeconds: 180},
			},
		},
		{
			ID:          "guarded-capture",
			Name:        "Guarded screenshot capture",
			Description: "Demonstrates condition + screenshot: first run a precondition check, then have the agent take a screenshot and broadcast it to the Dashboard",
			Category:    "monitor",
			Steps: []models.WorkflowStep{
				{
					ID:   "guard",
					Name: "Evaluate condition",
					Type: "condition",
					Parameters: map[string]any{
						"value":    true,
						"operator": "truthy",
					},
				},
				{
					ID:             "capture",
					Name:           "Remote screenshot",
					Type:           "screenshot",
					DependsOn:      []string{"guard"},
					TimeoutSeconds: 30,
					Parameters: map[string]any{
						"displayId": 0,
					},
				},
			},
		},
	}
}
