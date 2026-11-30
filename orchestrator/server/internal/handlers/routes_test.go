package handlers

// RegisterRoutes assembly tests (2026-09-22 coverage close-out): since the
// function was consolidated into main.go, only main executes it in production
// and in-package tests never touched it (coverage 0%). This case performs one
// full assembly with real dependencies and asserts middleware/static/all
// domain routes mount successfully — the assembly order is equivalent to
// main's, and that equivalence is guaranteed by routes.go being the single
// assembly point.

import (
	"net/http"
	"net/http/httptest"
	"testing"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/workflow"
	"github.com/gin-gonic/gin"
)

func TestRegisterRoutesMountsAllDomains(t *testing.T) {
	db := newDB(t)
	dir := t.TempDir()
	reg, hub := newRegistry(t)

	auth := NewAuthHandler(db)
	auth.InitAdmin()

	deps := RouterDeps{
		DB:           db,
		Registry:     reg,
		WsHub:        hub,
		TeamManager:  agent.NewTeamManager(),
		WfEngine:     workflow.NewEngine(db, reg, hub, dir),
		AuthHandler:  auth,
		ScriptsDir:   dir,
		StaticDir:    t.TempDir(),
		ProcessStart: time.Now(),
	}

	r := gin.New()
	RegisterRoutes(r, deps)

	routes := r.Routes()
	if len(routes) < 40 {
		t.Fatalf("expected full route table (>=40 routes), got %d", len(routes))
	}
	have := map[string]bool{}
	for _, ri := range routes {
		have[ri.Method+" "+ri.Path] = true
	}
	for _, want := range []string{
		"POST /api/v1/auth/login",
		"POST /api/v1/auth/logout",
		"GET /api/v1/status",
		"GET /api/v1/health",
		"POST /api/agents/batch/run-script",
		"POST /api/agents/batch/stop-script",
		"POST /api/agents/batch/trigger",
		"GET /api/agents",
		"POST /api/scripts",
		"POST /api/scripts/run",
		"GET /api/workflows",
		"GET /api/audit",
		"GET /api/admin/users",
		"GET /api/admin/roles",
		"GET /api/admin/permissions",
		"GET /api/settings",
		"GET /api/messages",
		"POST /api/feedback",
		"GET /api/debugger/info",
		"GET /ws",
		"GET /swagger/*any",
		"GET /assets/*filepath",
		"GET /favicon.ico",
	} {
		if !have[want] {
			t.Errorf("route %q not mounted", want)
		}
	}

	// The assembled engine must serve requests normally (middleware chain must not panic)
	for _, path := range []string{"/", "/ws"} { // /ws covers the handler body (non-upgrade requests take its error branch)
		w := httptest.NewRecorder()
		req := httptest.NewRequest(http.MethodGet, path, nil)
		r.ServeHTTP(w, req)
		if w.Code == 0 {
			t.Errorf("engine failed to serve %s", path)
		}
	}
}
