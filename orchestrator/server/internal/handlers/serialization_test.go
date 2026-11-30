package handlers

import (
	"net/http"
	"net/http/httptest"
	"testing"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/workflow"
	"github.com/gin-gonic/gin"
)

// toJSONMap's three branches: marshal failure / unmarshal failure / normal round trip.
func TestToJSONMapBranches(t *testing.T) {
	// chan cannot be json.Marshal'd → empty map
	if got := toJSONMap(map[string]any{"ch": make(chan int)}); len(got) != 0 {
		t.Errorf("marshal failure should return empty map, got %v", got)
	}
	// JSON string cannot be unmarshaled into a map → empty map
	if got := toJSONMap("plain-string"); len(got) != 0 {
		t.Errorf("unmarshal failure should return empty map, got %v", got)
	}
	// Normal struct round trip
	got := toJSONMap(struct {
		A int    `json:"a"`
		B string `json:"b"`
	}{A: 1, B: "x"})
	if got["a"] != float64(1) || got["b"] != "x" {
		t.Errorf("unexpected roundtrip result: %v", got)
	}
}

// toMap is a thin wrapper over toJSONMap, verifying TriggerConfigRequest's JSON round trip.
func TestToMapThinWrapper(t *testing.T) {
	enabled := true
	req := &TriggerConfigRequest{Name: "t1", Enabled: &enabled}
	got := req.toMap()
	if got["name"] != "t1" || got["enabled"] != true {
		t.Errorf("unexpected toMap result: %v", got)
	}
}

// Workflow creation serialization failure branches: when Steps/SharedContext
// contain values that cannot be JSON-serialized, the API should return 500
// (SetSteps/SetContext error paths) and not persist anything.
func TestWorkflowCreateSerializationFailureBranches(t *testing.T) {
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	reg, hub := newRegistry(t)
	engine := workflow.NewEngine(db, reg, hub, t.TempDir())
	wh := NewWorkflowHandler(engine, db)

	// SetSteps fails: step params contain a chan
	c, _ := gin.CreateTestContext(httptest.NewRecorder())
	c.Request = httptest.NewRequest("POST", "/workflows", nil)
	c.Set("user_id", uint(1))
	c.Set("username", "admin")
	c.Set("role", "admin")
	wh.handleCreateParsed(c, CreateWorkflowRequest{
		Name: "ser-fail-steps",
		Steps: []models.WorkflowStep{{
			ID:         "s1",
			Type:       "wait",
			Parameters: map[string]any{"bad": make(chan int)},
		}},
	})
	if c.Writer.Status() != http.StatusInternalServerError {
		t.Fatalf("SetSteps failure: expected 500, got %d", c.Writer.Status())
	}

	// SetContext fails: SharedContext contains a chan
	wh.handleCreateParsed(c, CreateWorkflowRequest{
		Name:          "ser-fail-ctx",
		Steps:         []models.WorkflowStep{{ID: "s1", Type: "wait"}},
		SharedContext: map[string]any{"bad": make(chan int)},
	})
	if c.Writer.Status() != http.StatusInternalServerError {
		t.Fatalf("SetContext failure: expected 500, got %d", c.Writer.Status())
	}

	// Nothing left in the database
	var wfCount int64
	db.Model(&models.Workflow{}).Where("name IN ?", []string{"ser-fail-steps", "ser-fail-ctx"}).Count(&wfCount)
	if wfCount != 0 {
		t.Errorf("no workflow should be persisted on serialization failure, got %d", wfCount)
	}
}
