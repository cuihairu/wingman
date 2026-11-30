// Package integration provides end-to-end integration tests for Agent->Orchestrator->Dashboard.
//
// The tests assemble a server stack isomorphic to main.go (real middleware chain + in-memory
// SQLite + RBAC seed + FrameListener + WebSocket Hub), simulate the runtime agent over TCP
// and the dashboard client over WebSocket, and cover four links:
//  1. Full agent lifecycle: register -> heartbeat -> timeout offline (lifecycle_test.go)
//  2. Screenshot report/capture -> Dashboard WebSocket broadcast (screenshot_test.go)
//  3. Workflow submit -> agent execution -> result return (workflow_test.go)
//  4. RBAC auth -> agent operation permission checks (rbac_test.go)
package integration

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"math/rand"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/agentstore"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/handlers"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/rbac"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/remoteticket"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/security"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/workflow"
	ws "github.com/cuihaitao/wingman/orchestrator/server/pkg/websocket"
	"github.com/gin-gonic/gin"
	"gorm.io/driver/sqlite"
	"gorm.io/gorm"
)

// testEnv aggregates every server component one integration test needs.
type testEnv struct {
	db         *gorm.DB
	hub        *ws.Hub
	registry   *agent.Registry
	listener   *agent.FrameListener
	httpSrv    *httptest.Server
	agentAddr  string
	scriptsDir string
}

// newTestEnvWithTokens starts the full stack with an agent-registration token whitelist
// (isomorphic to newTestEnv, only the listener gets tokens injected; see
// docs/agent-token-auth-design.md §7).
func newTestEnvWithTokens(t *testing.T, tokens ...string) *testEnv {
	env := newTestEnv(t)
	env.listener.SetAgentTokens(tokens)
	return env
}

// newTestEnv starts an isolated orchestrator stack: in-memory SQLite + RBAC seed + built-in
// users + WebSocket Hub + Agent Registry + FrameListener + real-middleware routes.
func newTestEnv(t *testing.T) *testEnv {
	t.Helper()
	gin.SetMode(gin.TestMode)
	t.Setenv("WINGMAN_JWT_SECRET", "integration-test-jwt-secret-0123456789abcdef")

	db := newMemoryDB(t)
	if err := rbac.Seed(db); err != nil {
		t.Fatalf("seed rbac: %v", err)
	}

	// Built-in users: admin superuser / operator / viewer read-only / ghostop disabled
	builtinUsers := []struct {
		username string
		password string
		role     string
		active   bool
	}{
		{"admin", "Admin123!", "admin", true},
		{"operator", "Operator123!", "operator", true},
		{"viewer", "Viewer123!", "viewer", true},
		{"ghostop", "Ghost123!", "operator", false},
	}
	for _, u := range builtinUsers {
		hashed, err := security.HashPassword(u.password)
		if err != nil {
			t.Fatalf("hash password for %s: %v", u.username, err)
		}
		user := models.User{Username: u.username, Password: hashed, Role: u.role, Active: u.active}
		if err := db.Create(&user).Error; err != nil {
			t.Fatalf("create user %s: %v", u.username, err)
		}
	}

	hub := ws.NewHub()
	go hub.Run()

	registry := agent.NewRegistry(hub)
	// Matches main.go: tags go through the DB-backed write-through/restore
	registry.SetTagStore(agentstore.NewAgentTagStore(db))

	listener := agent.NewFrameListener(registry, hub)
	// Matches main.go: script output events are persisted to ExecutionLog
	listener.SetScriptOutputHandler(func(agentID string, data map[string]any) {
		scriptID, _ := data["scriptId"].(string)
		message, _ := data["message"].(string)
		level, _ := data["level"].(string)
		if level == "" {
			level = "info"
		}
		db.Create(&models.ExecutionLog{ScriptID: scriptID, Output: message, Level: level})
	})

	scriptsDir := t.TempDir()
	wfEngine := workflow.NewEngine(db, registry, hub, scriptsDir)

	agentAddr := reserveAddr(t)
	if err := listener.Start(agentAddr); err != nil {
		t.Fatalf("start frame listener on %s: %v", agentAddr, err)
	}

	env := &testEnv{
		db:         db,
		hub:        hub,
		registry:   registry,
		listener:   listener,
		agentAddr:  agentAddr,
		scriptsDir: scriptsDir,
	}
	env.httpSrv = httptest.NewServer(buildRouter(db, registry, hub, wfEngine, scriptsDir, listener.GetTeamManager()))
	t.Cleanup(env.httpSrv.Close)
	t.Cleanup(listener.Stop)
	return env
}

// buildRouter assembles a route subset isomorphic to main.go (real AuthRequired/RoleRequired/
// PermissionRequired middleware chains), covering the endpoints the four test scenarios need.
func buildRouter(db *gorm.DB, registry *agent.Registry, hub *ws.Hub, wfEngine *workflow.Engine, scriptsDir string, teamMgr *agent.TeamManager) *gin.Engine {
	authHandler := handlers.NewAuthHandler(db)
	agentHandler := handlers.NewAgentHandler(registry, db)
	screenshotHandler := handlers.NewScreenshotHandler(hub)
	scriptHandler := handlers.NewScriptHandler(db, scriptsDir, registry)
	triggerHandler := handlers.NewTriggerHandler(registry, db)
	wfHandler := handlers.NewWorkflowHandler(wfEngine, db)
	teamHandler := handlers.NewTeamHandler(db, teamMgr)
	batchHandler := handlers.NewBatchHandler(db, scriptsDir, registry)

	r := gin.New()

	v1 := r.Group("/api/v1")
	// Note: no rate-limit middleware -- the global limiter counts per IP and would trigger 429s
	// across tests; rate limiting is already covered by unit tests.
	v1.POST("/auth/login", authHandler.HandleLogin)

	v1Admin := v1.Group("", middleware.AuthRequired(), middleware.RoleRequired("admin"))
	{
		v1Admin.POST("/screenshot", screenshotHandler.HandleScreenshot)
	}

	api := r.Group("/api")
	api.Use(middleware.AuthRequired())
	{
		// Read-only endpoints - accessible to every logged-in user
		api.GET("/agents", agentHandler.HandleList)
		api.GET("/agents/:agentId", agentHandler.HandleGet)
		api.GET("/agents/:agentId/triggers", triggerHandler.HandleList)
		api.GET("/workflows", wfHandler.HandleList)
		api.GET("/workflows/:id", wfHandler.HandleGet)
		api.GET("/workflows/:id/steps/:stepId/status", wfHandler.HandleGetStepStatus)
		api.GET("/scripts", scriptHandler.HandleList)

		// agents:manage
		agentsMgmt := api.Group("")
		agentsMgmt.Use(middleware.PermissionRequired(db, "agents:manage"))
		{
			agentsMgmt.POST("/teams", teamHandler.HandleCreate)
			agentsMgmt.POST("/agents/batch/trigger", batchHandler.HandleBatchTrigger)
			agentsMgmt.POST("/agents/:agentId/shutdown", agentHandler.HandleShutdown)
			agentsMgmt.PUT("/agents/:agentId/tags", agentHandler.HandleSetTags)
			agentsMgmt.POST("/agents/:agentId/triggers/toggle", triggerHandler.HandleToggle)
			agentsMgmt.POST("/agents/:agentId/triggers", triggerHandler.HandleCreate)
			agentsMgmt.PUT("/agents/:agentId/triggers/:triggerId", triggerHandler.HandleUpdate)
			agentsMgmt.DELETE("/agents/:agentId/triggers/:triggerId", triggerHandler.HandleRemove)
		}

		// workflows:run
		workflowsRun := api.Group("")
		workflowsRun.Use(middleware.PermissionRequired(db, "workflows:run"))
		{
			workflowsRun.POST("/workflows", wfHandler.HandleCreate)
			workflowsRun.POST("/workflows/:id/cancel", wfHandler.HandleCancel)
		}

		// scripts:edit
		scriptsEdit := api.Group("")
		scriptsEdit.Use(middleware.PermissionRequired(db, "scripts:edit"))
		{
			scriptsEdit.POST("/scripts", scriptHandler.HandleCreate)
		}

		// scripts:run
		scriptsRun := api.Group("")
		scriptsRun.Use(middleware.PermissionRequired(db, "scripts:run"))
		{
			scriptsRun.POST("/scripts/run", scriptHandler.HandleRun)
			scriptsRun.POST("/scripts/stop", scriptHandler.HandleStop)
			scriptsRun.POST("/scripts/logs", scriptHandler.HandleLogs)
			scriptsRun.POST("/agents/batch/run-script", batchHandler.HandleBatchRunScript)
			scriptsRun.POST("/agents/batch/stop-script", batchHandler.HandleBatchStopScript)
		}
	}

	// Remote desktop (Guacamole pixel plane): mounted isomorphically with main.go (ticket REST
	// inside the desktop permission group; the WS tunnel sits outside the /api group -- the
	// ticket is itself the credential).
	// The guacd address is injected via WINGMAN_GUACD_E2E_GUACD (e2e tests; loopback default
	// when unset); the two recording paths are injected via
	// WINGMAN_GUACD_RECORDING_PATH/WINGMAN_RECORDING_DIR (e2e recording cases; unset = recording off).
	tickets := remoteticket.NewManager()
	guacHandler := handlers.NewGuacamoleHandler(db, registry, tickets, os.Getenv("WINGMAN_GUACD_E2E_GUACD"),
		"", os.Getenv("WINGMAN_GUACD_RECORDING_PATH"), os.Getenv("WINGMAN_RECORDING_DIR"))
	desktopAPI := api.Group("", middleware.PermissionRequired(db, "desktop:view", "desktop:control"))
	desktopAPI.POST("/remote/tickets", guacHandler.HandleTicketCreate)
	r.GET("/api/remote/guacamole", guacHandler.HandleWS)
	// Session recording retrieval (design §16): isomorphic with main.go
	recordingsHandler := handlers.NewRecordingsHandler(db, os.Getenv("WINGMAN_RECORDING_DIR"))
	recordingsView := api.Group("", middleware.PermissionRequired(db, "desktop:view"))
	recordingsView.GET("/remote/recordings", recordingsHandler.HandleList)
	recordingsView.GET("/remote/recordings/:name/download", recordingsHandler.HandleDownload)
	recordingsCtrl := api.Group("", middleware.PermissionRequired(db, "desktop:control"))
	recordingsCtrl.DELETE("/remote/recordings/:name", recordingsHandler.HandleDelete)

	r.GET("/ws", func(c *gin.Context) { ws.HandleWebSocket(c, hub) })
	return r
}

// ---------- database ----------

func newMemoryDB(t *testing.T) *gorm.DB {
	t.Helper()
	safe := strings.Map(func(r rune) rune {
		switch {
		case r >= 'a' && r <= 'z', r >= 'A' && r <= 'Z', r >= '0' && r <= '9', r == '_':
			return r
		default:
			return '_'
		}
	}, t.Name())
	dsn := fmt.Sprintf("file:itgr_%s_%d?mode=memory&cache=shared&_busy_timeout=5000", safe, rand.Int63())
	db, err := gorm.Open(sqlite.Open(dsn), &gorm.Config{})
	if err != nil {
		t.Fatalf("open sqlite: %v", err)
	}
	// With cache=shared, concurrent writes from multiple connections trigger SQLITE_LOCKED
	// (not covered by busy_timeout): UPDATEs silently fail when the engine's background
	// goroutine and HTTP requests persist concurrently. Capping to one connection serializes
	// every operation onto a single SQLite handle.
	if sqlDB, err := db.DB(); err == nil {
		sqlDB.SetMaxOpenConns(1)
	}
	if err := models.AutoMigrate(db); err != nil {
		t.Fatalf("migrate: %v", err)
	}
	return db
}

// reserveAddr probes a free local port for the FrameListener to use.
func reserveAddr(t *testing.T) string {
	t.Helper()
	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatalf("reserve addr: %v", err)
	}
	defer ln.Close()
	return ln.Addr().String()
}

// ---------- HTTP helpers ----------

type apiResult struct {
	Status int
	Body   []byte
}

func (e *testEnv) do(t *testing.T, method, path, token string, body any) apiResult {
	t.Helper()
	var reader io.Reader
	if body != nil {
		raw, err := json.Marshal(body)
		if err != nil {
			t.Fatalf("marshal request body for %s %s: %v", method, path, err)
		}
		reader = bytes.NewReader(raw)
	}
	req, err := http.NewRequest(method, e.httpSrv.URL+path, reader)
	if err != nil {
		t.Fatalf("build request %s %s: %v", method, path, err)
	}
	if body != nil {
		req.Header.Set("Content-Type", "application/json")
	}
	if token != "" {
		req.Header.Set("Authorization", "Bearer "+token)
	}
	resp, err := e.httpSrv.Client().Do(req)
	if err != nil {
		t.Fatalf("%s %s: %v", method, path, err)
	}
	defer resp.Body.Close()
	raw, _ := io.ReadAll(resp.Body)
	return apiResult{Status: resp.StatusCode, Body: raw}
}

func builtinPassword(username string) string {
	switch username {
	case "admin":
		return "Admin123!"
	case "operator":
		return "Operator123!"
	case "viewer":
		return "Viewer123!"
	case "ghostop":
		return "Ghost123!"
	}
	return ""
}

// loginWith logs in as the given built-in user, requires wantStatus, and returns the JWT on success.
func (e *testEnv) loginWith(t *testing.T, username string, wantStatus int) string {
	t.Helper()
	res := e.do(t, "POST", "/api/v1/auth/login", "", map[string]string{
		"username": username,
		"password": builtinPassword(username),
	})
	if res.Status != wantStatus {
		t.Fatalf("login %s: got %d want %d (%s)", username, res.Status, wantStatus, res.Body)
	}
	if wantStatus != http.StatusOK {
		return ""
	}
	var resp struct {
		Token string `json:"token"`
	}
	if err := json.Unmarshal(res.Body, &resp); err != nil || resp.Token == "" {
		t.Fatalf("login %s: no token in response (%s)", username, res.Body)
	}
	return resp.Token
}

func (e *testEnv) login(t *testing.T, username string) string {
	t.Helper()
	return e.loginWith(t, username, http.StatusOK)
}

func (e *testEnv) getAgentJSON(t *testing.T, token, agentID string) map[string]any {
	t.Helper()
	res := e.do(t, "GET", "/api/agents/"+agentID, token, nil)
	if res.Status != http.StatusOK {
		t.Fatalf("GET agent %s: %d %s", agentID, res.Status, res.Body)
	}
	var resp struct {
		Data map[string]any `json:"data"`
	}
	if err := json.Unmarshal(res.Body, &resp); err != nil {
		t.Fatalf("decode agent %s: %v", agentID, err)
	}
	return resp.Data
}

func (e *testEnv) waitForAgentStatus(t *testing.T, token, agentID, want string) map[string]any {
	t.Helper()
	var data map[string]any
	waitUntil(t, 5*time.Second, fmt.Sprintf("agent %s status becomes %s", agentID, want), func() bool {
		data = e.getAgentJSON(t, token, agentID)
		return data["status"] == want
	})
	return data
}

func (e *testEnv) createWorkflow(t *testing.T, token, name string, steps []map[string]any) uint {
	t.Helper()
	res := e.do(t, "POST", "/api/workflows", token, map[string]any{"name": name, "steps": steps})
	if res.Status != http.StatusOK {
		t.Fatalf("create workflow %s: %d %s", name, res.Status, res.Body)
	}
	var resp struct {
		Data struct {
			WorkflowID uint `json:"workflowId"`
		} `json:"data"`
	}
	if err := json.Unmarshal(res.Body, &resp); err != nil || resp.Data.WorkflowID == 0 {
		t.Fatalf("create workflow %s: bad response %s", name, res.Body)
	}
	return resp.Data.WorkflowID
}

func (e *testEnv) getStepStatus(t *testing.T, token string, workflowID uint, stepID string) map[string]any {
	t.Helper()
	res := e.do(t, "GET", fmt.Sprintf("/api/workflows/%d/steps/%s/status", workflowID, stepID), token, nil)
	if res.Status != http.StatusOK {
		t.Fatalf("GET step status %s/%d: %d %s", stepID, workflowID, res.Status, res.Body)
	}
	var resp struct {
		Data map[string]any `json:"data"`
	}
	if err := json.Unmarshal(res.Body, &resp); err != nil {
		t.Fatalf("decode step status: %v", err)
	}
	return resp.Data
}

func (e *testEnv) waitForWorkflowStatus(t *testing.T, token string, workflowID uint, want string) map[string]any {
	t.Helper()
	var last map[string]any
	waitUntil(t, 10*time.Second, fmt.Sprintf("workflow %d reaches status %s", workflowID, want), func() bool {
		res := e.do(t, "GET", fmt.Sprintf("/api/workflows/%d", workflowID), token, nil)
		if res.Status != http.StatusOK {
			return false
		}
		var resp struct {
			Data map[string]any `json:"data"`
		}
		if err := json.Unmarshal(res.Body, &resp); err != nil {
			return false
		}
		last = resp.Data
		return resp.Data["status"] == want
	})
	return last
}

// ---------- generic waiting ----------

func waitUntil(t *testing.T, timeout time.Duration, desc string, cond func() bool) {
	t.Helper()
	deadline := time.Now().Add(timeout)
	for time.Now().Before(deadline) {
		if cond() {
			return
		}
		time.Sleep(15 * time.Millisecond)
	}
	t.Fatalf("condition not met within %v: %s", timeout, desc)
}
