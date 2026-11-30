package agentstore

import (
	"encoding/json"
	"log"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"gorm.io/gorm"
)

// agentCapabilityStore implements read/write access to the
// models.Agent.Capabilities column (JSON text). The Registry uses it via the
// agent.CapabilityStore interface to avoid depending on gorm directly
// (isomorphic with the TagStore in tagstore.go; all DB IO runs outside
// locks).
type agentCapabilityStore struct {
	db *gorm.DB
}

// NewAgentCapabilityStore builds a capability-set persistence backend on top
// of the models.Agent table. The CapabilityStore interface has no hostname/ip,
// so rows are created with them empty (the registration flow fills in the
// metadata along the way via TagStore).
func NewAgentCapabilityStore(db *gorm.DB) agent.CapabilityStore {
	return agentCapabilityStore{db: db}
}

// LoadCapabilities reads the persisted capability set; returns (nil, false) when there is no record or parsing fails.
func (s agentCapabilityStore) LoadCapabilities(agentID string) ([]string, bool) {
	if s.db == nil {
		return nil, false
	}
	var rec models.Agent
	// Find does not produce ErrRecordNotFound; a hit is decided by whether the primary key is zero
	s.db.Select("id", "capabilities").Where("agent_id = ?", agentID).Limit(1).Find(&rec)
	if rec.ID == 0 || rec.Capabilities == "" {
		return nil, false
	}
	var caps []string
	if err := json.Unmarshal([]byte(rec.Capabilities), &caps); err != nil {
		log.Printf("[CapabilityStore] Failed to parse capabilities for %s: %v", agentID, err)
		return nil, false
	}
	return caps, true
}

// SaveCapabilities persists the capability set: creates a row when absent,
// updates when present.
// An empty set is persisted as "[]" so the clear semantics round-trips.
func (s agentCapabilityStore) SaveCapabilities(agentID string, caps []string) error {
	if s.db == nil {
		return nil
	}
	if caps == nil {
		caps = []string{}
	}
	// MarshalJSON on []string always succeeds
	payload, _ := json.Marshal(caps)

	var rec models.Agent
	s.db.Select("id").Where("agent_id = ?", agentID).Limit(1).Find(&rec)
	if rec.ID == 0 {
		return s.db.Create(&models.Agent{
			AgentID:      agentID,
			Status:       "offline",
			Capabilities: string(payload),
		}).Error
	}
	return s.db.Model(&models.Agent{}).Where("id = ?", rec.ID).Updates(map[string]any{
		"capabilities": string(payload),
	}).Error
}
