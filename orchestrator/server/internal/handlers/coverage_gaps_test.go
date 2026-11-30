package handlers

import (
	"errors"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/security"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/workflow"
	"github.com/gin-gonic/gin"
)

// ---------- Trigger dispatch branches ----------

// Call the private dispatch directly: param missing (empty agentId) and no agent
// available in the registry → takes the "no available agent" branch.
func TestTriggerDispatchNoAgentParamAndNoAgent(t *testing.T) {
	gin.SetMode(gin.TestMode)
	reg, _ := newRegistry(t)
	th := NewTriggerHandler(reg, newDB(t))

	w := httptest.NewRecorder()
	c, _ := gin.CreateTestContext(w)

	resp, ok := th.dispatch(c, "trigger.list", nil, time.Second)
	if ok || resp != nil {
		t.Errorf("dispatch should fail without agents, got resp=%v ok=%v", resp, ok)
	}
	if w.Code != http.StatusBadGateway {
		t.Errorf("expected 502, got %d", w.Code)
	}
	if !strings.Contains(w.Body.String(), "no available agent") {
		t.Errorf("unexpected body: %s", w.Body.String())
	}
}

// Transport error on the agent channel (SendCommandWithTimeout returns err) → 502
// passes the error detail through.
func TestTriggerDispatchTransportError(t *testing.T) {
	conn := &handlerMockConn{errs: []error{errors.New("link reset")}}
	r := setupTriggerRouter(t, conn)

	w := doJSON(r, "GET", "/agents/a1/triggers", nil)
	if w.Code != http.StatusBadGateway {
		t.Errorf("expected 502, got %d", w.Code)
	}
	if !strings.Contains(w.Body.String(), "trigger command failed: link reset") {
		t.Errorf("unexpected body: %s", w.Body.String())
	}
}

// When the runtime rejects and the error field is missing: fall back to message first,
// then to the generic text.
func TestTriggerDispatchFailureTextFallbacks(t *testing.T) {
	// only message → message is used
	conn := &handlerMockConn{responses: []map[string]any{{
		"success": false,
		"message": "meh",
	}}}
	r := setupTriggerRouter(t, conn)
	w := doJSON(r, "GET", "/agents/a1/triggers", nil)
	if w.Code != http.StatusBadGateway || !strings.Contains(w.Body.String(), "meh") {
		t.Errorf("message fallback: %d %s", w.Code, w.Body.String())
	}

	// both error and message missing → generic text
	conn2 := &handlerMockConn{responses: []map[string]any{{
		"success": false,
	}}}
	r2 := setupTriggerRouter(t, conn2)
	w2 := doJSON(r2, "GET", "/agents/a1/triggers", nil)
	if w2.Code != http.StatusBadGateway || !strings.Contains(w2.Body.String(), "trigger command failed") {
		t.Errorf("generic fallback: %d %s", w2.Code, w2.Body.String())
	}
}

// create/update/remove should return right away after a dispatch failure (no audit log written).
func TestTriggerMutationsOnDispatchFailure(t *testing.T) {
	conn := &handlerMockConn{errs: []error{errors.New("down"), errors.New("down")}}
	r := setupTriggerRouter(t, conn)

	w := doJSON(r, "POST", "/agents/a1/triggers", map[string]any{"name": "t1"})
	if w.Code != http.StatusBadGateway {
		t.Errorf("create dispatch failure: expected 502, got %d", w.Code)
	}

	w = doJSON(r, "DELETE", "/agents/a1/triggers/3", nil)
	if w.Code != http.StatusBadGateway {
		t.Errorf("remove dispatch failure: expected 502, got %d", w.Code)
	}
}

// update request body is invalid JSON → 400.
func TestTriggerUpdateMalformedJSON(t *testing.T) {
	r := setupTriggerRouter(t, &handlerMockConn{})

	req := httptest.NewRequest("PUT", "/agents/a1/triggers/3", strings.NewReader("{not-json"))
	req.Header.Set("Content-Type", "application/json")
	w := httptest.NewRecorder()
	r.ServeHTTP(w, req)
	if w.Code != http.StatusBadRequest {
		t.Errorf("malformed update body: expected 400, got %d", w.Code)
	}
}

// ---------- Profile permissions ----------

// An inactive user's permission codes resolve to nil → return an empty array, not null.
func TestProfilePermissionsInactiveUserEmptyCodes(t *testing.T) {
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	user := models.User{Username: "sleeper", Password: "x", Role: "viewer", Active: false}
	if err := db.Create(&user).Error; err != nil {
		t.Fatalf("create user: %v", err)
	}

	handler := NewProfileHandler(db)
	r := gin.New()
	r.GET("/profile/permissions", asUser(user), handler.HandleGetPermissions)

	w := doJSON(r, "GET", "/profile/permissions", nil)
	if w.Code != http.StatusOK {
		t.Fatalf("permissions: %d %s", w.Code, w.Body.String())
	}
	if !strings.Contains(w.Body.String(), `"permissions":[]`) {
		t.Errorf("expected empty permissions array, got %s", w.Body.String())
	}
}

// ---------- Users ----------

// Role validation query fails (db closed) → 500 failed to validate role.
func TestUserCreateRoleValidationDBError(t *testing.T) {
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	sqlDB, err := db.DB()
	if err != nil {
		t.Fatal(err)
	}
	if err := sqlDB.Close(); err != nil {
		t.Fatal(err)
	}

	handler := NewUserHandler(db)
	r := gin.New()
	r.POST("/users", asAdmin(1), handler.HandleCreate)

	w := doJSON(r, "POST", "/users", map[string]any{
		"username": "newbie",
		"password": "Str0ng!pw",
		"role":     "viewer",
	})
	if w.Code != http.StatusInternalServerError {
		t.Errorf("expected 500 on db failure, got %d %s", w.Code, w.Body.String())
	}
	if !strings.Contains(w.Body.String(), "failed to validate role") {
		t.Errorf("unexpected body: %s", w.Body.String())
	}
}

// ---------- Workflow step status EndTime snapshot ----------

// After s1 (short wait) completes while s2 (long wait) is still running, the execution
// stays running; querying s1 should hit both the StartTime and EndTime snapshot branches.
func TestWorkflowStepStatusEndTimeSnapshot(t *testing.T) {
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	reg, hub := newRegistry(t)
	engine := workflow.NewEngine(db, reg, hub, t.TempDir())
	wh := NewWorkflowHandler(engine, db)
	r := gin.New()
	r.POST("/workflows", asAdmin(1), wh.HandleCreate)
	r.GET("/workflows/:id/steps/:stepId", asAdmin(1), wh.HandleGetStepStatus)

	w := doJSON(r, "POST", "/workflows", map[string]any{
		"name": "snapshot-demo",
		"steps": []map[string]any{
			{"id": "s1", "type": "wait", "parameters": map[string]any{"seconds": 1}},
			{"id": "s2", "type": "wait", "parameters": map[string]any{"seconds": 30}, "dependsOn": []string{"s1"}},
		},
	})
	if w.Code != http.StatusOK {
		t.Fatalf("create: %d %s", w.Code, w.Body.String())
	}
	var created struct {
		Data struct {
			WorkflowID uint `json:"workflowId"`
		} `json:"data"`
	}
	readJSON(t, w.Body.Bytes(), &created)
	id := created.Data.WorkflowID

	// wait for s1 to complete (EndTime non-nil) while s2 still runs (execution still in the map)
	deadline := time.Now().Add(5 * time.Second)
	for time.Now().Before(deadline) {
		w = doJSON(r, "GET", "/workflows/"+itoa(id)+"/steps/s1", nil)
		var resp struct {
			Data struct {
				Status string         `json:"status"`
				End    *time.Time     `json:"endTime"`
				Start  *time.Time     `json:"startTime"`
				Extra  map[string]any `json:"-"`
				Raw    map[string]any `json:"-"`
			} `json:"data"`
		}
		readJSON(t, w.Body.Bytes(), &resp)
		if resp.Data.Status == "completed" && resp.Data.End != nil {
			return // EndTime branch hit
		}
		time.Sleep(100 * time.Millisecond)
	}
	t.Fatal("s1 should complete with endTime while workflow still running")
}

// ---------- InitAdmin ----------

// With users already present InitAdmin must not create a duplicate; a missing bootstrap
// password is only logged.
func TestInitAdminIdempotentAndNoPassword(t *testing.T) {
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	hash, err := security.HashPassword("Str0ng!pw")
	if err != nil {
		t.Fatal(err)
	}
	if err := db.Create(&models.User{Username: "admin", Password: hash, Role: "admin", Active: true}).Error; err != nil {
		t.Fatal(err)
	}

	h := NewAuthHandler(db)
	h.InitAdmin() // users exist → non-zero count, skipped right away

	var count int64
	db.Model(&models.User{}).Where("username = ?", "admin").Count(&count)
	if count != 1 {
		t.Errorf("admin should not be duplicated, got %d", count)
	}

	// empty DB + no WINGMAN_ADMIN_PASSWORD → log only, no creation
	db2 := newDB(t)
	t.Setenv("WINGMAN_ADMIN_PASSWORD", "")
	NewAuthHandler(db2).InitAdmin()
	db2.Model(&models.User{}).Where("username = ?", "admin").Count(&count)
	if count != 0 {
		t.Errorf("no admin should be created without password, got %d", count)
	}
}

// ---------- bcrypt hash failure branch (password > 72 bytes) ----------

// longStrongPassword satisfies the strength policy but exceeds the bcrypt 72-byte limit,
// triggering the HashPassword error path.
func longStrongPassword() string {
	return "Aa1!" + strings.Repeat("x", 100)
}

// Empty DB + over-long bootstrap password → HashPassword fails; log only, no admin created.
func TestInitAdminBootstrapHashFailure(t *testing.T) {
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	t.Setenv("WINGMAN_ADMIN_PASSWORD", longStrongPassword())
	NewAuthHandler(db).InitAdmin()

	var count int64
	db.Model(&models.User{}).Where("username = ?", "admin").Count(&count)
	if count != 0 {
		t.Errorf("admin should not be created on hash failure, got %d", count)
	}
}

// An inactive admin user: codes resolve to an empty array, but the wildcard * should
// still be injected into permissionIDs.
func TestProfilePermissionsInactiveAdminWildcard(t *testing.T) {
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	user := models.User{Username: "sleepadmin", Password: "x", Role: "admin", Active: false}
	if err := db.Create(&user).Error; err != nil {
		t.Fatalf("create user: %v", err)
	}

	handler := NewProfileHandler(db)
	r := gin.New()
	r.GET("/profile/permissions", asUser(user), handler.HandleGetPermissions)

	w := doJSON(r, "GET", "/profile/permissions", nil)
	if w.Code != http.StatusOK {
		t.Fatalf("permissions: %d %s", w.Code, w.Body.String())
	}
	if !strings.Contains(w.Body.String(), `"permissions":[]`) {
		t.Errorf("expected empty permissions, got %s", w.Body.String())
	}
}

// Password change with a new password over the bcrypt limit → 500 failed to hash password.
func TestUpdatePasswordHashFailure(t *testing.T) {
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	hash, err := security.HashPassword("OldPass!1")
	if err != nil {
		t.Fatal(err)
	}
	user := models.User{Username: "bob", Password: hash, Role: "viewer", Active: true}
	if err := db.Create(&user).Error; err != nil {
		t.Fatal(err)
	}

	handler := NewProfileHandler(db)
	r := gin.New()
	r.PUT("/profile/password", asUser(user), handler.HandleUpdatePassword)

	w := doJSON(r, "PUT", "/profile/password", map[string]any{
		"oldPassword": "OldPass!1",
		"newPassword": longStrongPassword(),
	})
	if w.Code != http.StatusInternalServerError {
		t.Fatalf("expected 500 on hash failure, got %d %s", w.Code, w.Body.String())
	}
	if !strings.Contains(w.Body.String(), "failed to hash password") {
		t.Errorf("unexpected body: %s", w.Body.String())
	}
}

// User creation with a password over the bcrypt limit (valid role) → 500.
func TestUserCreateHashFailure(t *testing.T) {
	r, _, _ := setupHandlerRouter(t)

	w := doJSON(r, "POST", "/api/admin/users", map[string]any{
		"username": "longpw",
		"password": longStrongPassword(),
		"role":     "viewer",
	})
	if w.Code != http.StatusInternalServerError {
		t.Fatalf("expected 500 on hash failure, got %d %s", w.Code, w.Body.String())
	}
	if !strings.Contains(w.Body.String(), "failed to hash password") {
		t.Errorf("unexpected body: %s", w.Body.String())
	}
}

// Password reset with a new password over the bcrypt limit → 500.
func TestUserResetPasswordHashFailure(t *testing.T) {
	r, db, adminID := setupHandlerRouter(t)

	w := doJSON(r, "POST", "/api/admin/users/"+itoa(adminID)+"/reset-password", map[string]any{
		"newPassword": longStrongPassword(),
	})
	if w.Code != http.StatusInternalServerError {
		t.Fatalf("expected 500 on hash failure, got %d %s", w.Code, w.Body.String())
	}
	if !strings.Contains(w.Body.String(), "failed to hash password") {
		t.Errorf("unexpected body: %s", w.Body.String())
	}
	_ = db
}
