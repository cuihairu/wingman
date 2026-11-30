package integration

import (
	"encoding/json"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

// TestWorkflowSubmitAgentExecuteResultChain covers the full chain:
// Dashboard submits a DAG workflow -> engine schedules by dependency -> agent
// executes run_script in order -> results flow back (success/failure) -> step
// status persisted -> WS progress broadcast -> script_output log persisted.
func TestWorkflowSubmitAgentExecuteResultChain(t *testing.T) {
	env := newTestEnv(t)
	admin := env.login(t, "admin")
	dash := newDashClient(t, env.httpSrv.URL, admin)

	a := newSimAgent(t, env.agentAddr, "it-worker-1", "wf-host", func(method string, data map[string]any) map[string]any {
		return map[string]any{"success": true, "message": "ok"}
	})
	env.waitForAgentStatus(t, admin, "it-worker-1", "online")

	// run_script inline dispatch reads the real script file (same as
	// single/batch sends), so write it to disk first
	if err := os.WriteFile(filepath.Join(env.scriptsDir, "e2e.lua"),
		[]byte("print('e2e')"), 0o644); err != nil {
		t.Fatalf("write e2e.lua: %v", err)
	}

	// 1) Submit the s1 -> s2 (serial dependency) workflow
	wfID := env.createWorkflow(t, admin, "e2e-chain", []map[string]any{
		{"id": "s1", "name": "第一步", "script": "e2e.lua"},                              // i18n-keep
		{"id": "s2", "name": "第二步", "script": "e2e.lua", "dependsOn": []string{"s1"}}, // i18n-keep
	})

	// 2) Engine finishes execution (agent returns success -> step completed -> workflow completed)
	env.waitForWorkflowStatus(t, admin, wfID, "completed")

	// 3) Both run_script commands reach the agent in dependency order
	cmds := a.waitForCommands(t, "run_script", 2, 3*time.Second)
	if len(cmds) > 2 {
		t.Errorf("run_script command count: got %d want 2", len(cmds))
	}
	for i, c := range cmds {
		path, _ := c.Data["path"].(string)
		if !strings.HasSuffix(path, "e2e.lua") || !strings.HasPrefix(path, env.scriptsDir) {
			t.Errorf("cmd[%d] path should be e2e.lua under the scripts dir, got %q", i, path)
		}
		if _, ok := c.Data["timeout"]; !ok {
			t.Errorf("cmd[%d] run_script should carry timeout", i)
		}
		if c.Data["content"] != "print('e2e')" {
			t.Errorf("cmd[%d] run_script should inline content, got %v", i, c.Data["content"])
		}
		if c.Data["language"] != "lua" {
			t.Errorf("cmd[%d] run_script should carry language=lua, got %v", i, c.Data["language"])
		}
	}
	// At is the agent-side time.Now(); Windows clock granularity may collide,
	// so assert non-strict ordering
	if cmds[1].At.Before(cmds[0].At) {
		t.Errorf("s2 command should not precede s1: s1@%v s2@%v", cmds[0].At, cmds[1].At)
	}

	// 4) Step status persisted: completed + worker ownership
	for _, stepID := range []string{"s1", "s2"} {
		status := env.getStepStatus(t, admin, wfID, stepID)
		if status["status"] != "completed" {
			t.Errorf("step %s status: got %v want completed", stepID, status["status"])
		}
		if status["workerId"] != "it-worker-1" {
			t.Errorf("step %s worker: got %v want it-worker-1", stepID, status["workerId"])
		}
	}

	// 5) Dashboard receives the submitted / progress / status_changed event chain
	dash.waitFor(3*time.Second, "workflow submitted", workflowEvent("submitted", func(inner map[string]any) bool {
		return inner["name"] == "e2e-chain"
	}))
	dash.waitFor(3*time.Second, "s1 completed progress", workflowEvent("progress", func(inner map[string]any) bool {
		return inner["stepId"] == "s1" && inner["status"] == "completed"
	}))
	dash.waitFor(3*time.Second, "workflow completed status", workflowEvent("status_changed", func(inner map[string]any) bool {
		return inner["status"] == "completed" && inner["workflowId"] == float64(wfID)
	}))

	// 6) Agent pushes script_output -> persisted + script/output WS broadcast + queryable via logs API
	a.pushEvent("script_output", map[string]any{
		"scriptId": "e2e",
		"message":  "hello from agent",
		"level":    "info",
	})
	dash.waitFor(3*time.Second, "script output broadcast", func(m wsMsg) bool {
		return m.Type == "script" && m.Data["event"] == "output"
	})
	waitUntil(t, 3*time.Second, "script_output queryable via logs API after persistence", func() bool {
		res := env.do(t, "POST", "/api/scripts/logs", admin, map[string]any{"executionId": "e2e"})
		if res.Status != http.StatusOK {
			return false
		}
		var resp struct {
			Data []struct {
				Level   string `json:"level"`
				Message string `json:"message"`
			} `json:"data"`
		}
		if err := json.Unmarshal(res.Body, &resp); err != nil {
			return false
		}
		return len(resp.Data) == 1 && resp.Data[0].Message == "hello from agent" && resp.Data[0].Level == "info"
	})

	// 7) Failure path: agent returns success=false -> step failed -> workflow failed
	a.setHandler(func(method string, data map[string]any) map[string]any {
		return map[string]any{"success": false, "message": "boom from agent"}
	})
	failID := env.createWorkflow(t, admin, "e2e-fail", []map[string]any{
		{"id": "f1", "script": "e2e.lua"},
	})
	env.waitForWorkflowStatus(t, admin, failID, "failed")
	failed := env.getStepStatus(t, admin, failID, "f1")
	if failed["status"] != "failed" {
		t.Errorf("f1 step status: got %v want failed", failed["status"])
	}
	if msg, _ := failed["message"].(string); !strings.Contains(msg, "boom from agent") {
		t.Errorf("f1 failure message should contain the agent-returned error, got %q", msg)
	}
	dash.waitFor(3*time.Second, "f1 failed progress", workflowEvent("progress", func(inner map[string]any) bool {
		return inner["stepId"] == "f1" && inner["status"] == "failed"
	}))
}
