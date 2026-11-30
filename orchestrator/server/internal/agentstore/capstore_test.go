package agentstore

import (
	"reflect"
	"testing"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
)

// CapabilityStore persistence roundtrip: Save → Load should restore; the
// empty-set clear semantics ("[]") should roundtrip; no record returns (nil, false).
func TestAgentCapabilityStoreRoundtrip(t *testing.T) {
	db := setupStoreDB(t)
	store := NewAgentCapabilityStore(db)

	// No record
	if _, ok := store.LoadCapabilities("ghost"); ok {
		t.Fatal("LoadCapabilities(ghost) should be (nil, false) for unknown agent")
	}

	// Save → Load roundtrip
	caps := []string{"screen.capture", "input.mouse", "custom.vendor.X"}
	if err := store.SaveCapabilities("a1", caps); err != nil {
		t.Fatalf("save: %v", err)
	}
	got, ok := store.LoadCapabilities("a1")
	if !ok {
		t.Fatal("load after save should hit")
	}
	if !reflect.DeepEqual(got, caps) {
		t.Errorf("roundtrip = %v, want %v", got, caps)
	}

	// Update existing row (repeated Save must not create a second row)
	if err := store.SaveCapabilities("a1", []string{"ocr"}); err != nil {
		t.Fatalf("resave: %v", err)
	}
	var count int64
	db.Model(&models.Agent{}).Count(&count)
	if count != 1 {
		t.Errorf("expected 1 agent row after repeated saves, got %d", count)
	}
	got, ok = store.LoadCapabilities("a1")
	if !ok || !reflect.DeepEqual(got, []string{"ocr"}) {
		t.Errorf("updated caps = %v (ok=%v), want [ocr]", got, ok)
	}

	// Empty-set clear semantics roundtrip
	if err := store.SaveCapabilities("a1", []string{}); err != nil {
		t.Fatalf("clear: %v", err)
	}
	got, ok = store.LoadCapabilities("a1")
	if !ok || len(got) != 0 {
		t.Errorf("cleared caps should roundtrip to empty slice, got %v (ok=%v)", got, ok)
	}
}
