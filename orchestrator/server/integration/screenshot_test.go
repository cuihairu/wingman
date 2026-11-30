package integration

import (
	"fmt"
	"net/http"
	"testing"
	"time"
)

const (
	reportedShotImage = "aGVsbG8gcmVwb3J0ZXIgc2NyZWVuc2hvdA=="
	agentShotImage    = "YWdlbnQtY2FwdHVyZWQtc2NyZWVuc2hvdA=="
)

// TestScreenshotAgentToDashboardBroadcast covers two screenshot links:
// A) reporter HTTP POST /api/v1/screenshot (ScreenshotReporter mode) -> WS broadcast;
// B) workflow screenshot step -> dispatch screenshot.capture -> agent returns the image -> WS broadcast.
func TestScreenshotAgentToDashboardBroadcast(t *testing.T) {
	env := newTestEnv(t)
	admin := env.login(t, "admin")
	dash := newDashClient(t, env.httpSrv.URL, admin)

	// ---- A) Reporter mode: HTTP POST -> screenshot broadcast ----
	res := env.do(t, "POST", "/api/v1/screenshot", admin, map[string]any{
		"image":     reportedShotImage,
		"width":     800,
		"height":    600,
		"timestamp": time.Now().UnixMilli(),
	})
	if res.Status != http.StatusOK {
		t.Fatalf("POST /api/v1/screenshot: %d %s", res.Status, res.Body)
	}
	msg := dash.waitFor(3*time.Second, "reported screenshot broadcast", func(m wsMsg) bool {
		return m.Type == "screenshot" && m.Data["image"] == reportedShotImage
	})
	if msg.Data["width"] != float64(800) || msg.Data["height"] != float64(600) {
		t.Errorf("broadcast missing dimensions: %+v", msg.Data)
	}

	// Missing image -> 400, and no new broadcast should be produced
	if res := env.do(t, "POST", "/api/v1/screenshot", admin, map[string]any{"width": 1}); res.Status != http.StatusBadRequest {
		t.Errorf("missing image: got %d want 400", res.Status)
	}

	// ---- B) Workflow screenshot step: the agent executes screenshot.capture ----
	a := newSimAgent(t, env.agentAddr, "it-shot-agent", "shot-host", func(method string, data map[string]any) map[string]any {
		if method == "screenshot.capture" {
			return map[string]any{
				"success": true,
				"data": map[string]any{
					"image":  agentShotImage,
					"width":  1024,
					"height": 768,
				},
			}
		}
		return map[string]any{"success": true}
	})
	env.waitForAgentStatus(t, admin, "it-shot-agent", "online")

	wfID := env.createWorkflow(t, admin, "e2e-screenshot", []map[string]any{
		{"id": "cap", "name": "capture screenshot", "type": "screenshot"},
	})
	env.waitForWorkflowStatus(t, admin, wfID, "completed")

	// The capture command really reached the agent and carries the timeout parameter
	cmds := a.waitForCommands(t, "screenshot.capture", 1, 3*time.Second)
	if _, ok := cmds[0].Data["timeout"]; !ok {
		t.Errorf("screenshot.capture command should carry timeout, data=%+v", cmds[0].Data)
	}

	// Step status carries worker attribution and the result message
	step := env.getStepStatus(t, admin, wfID, "cap")
	if step["status"] != "completed" {
		t.Errorf("cap step status: got %v want completed", step["status"])
	}
	if step["workerId"] != "it-shot-agent" {
		t.Errorf("cap step worker: got %v want it-shot-agent", step["workerId"])
	}

	// The screenshot returned by the agent is broadcast to the dashboard via the orchestrator, with workflow context
	shot := dash.waitFor(3*time.Second, "workflow screenshot broadcast", func(m wsMsg) bool {
		return m.Type == "screenshot" && m.Data["image"] == agentShotImage && m.Data["stepId"] == "cap"
	})
	if shot.Data["workerId"] != "it-shot-agent" {
		t.Errorf("screenshot broadcast workerId: got %v", shot.Data["workerId"])
	}
	if fmt.Sprint(shot.Data["workflowId"]) != fmt.Sprint(wfID) {
		t.Errorf("screenshot broadcast workflowId: got %v want %d", shot.Data["workflowId"], wfID)
	}
	if shot.Data["width"] != float64(1024) {
		t.Errorf("screenshot broadcast width: got %v", shot.Data["width"])
	}
}
