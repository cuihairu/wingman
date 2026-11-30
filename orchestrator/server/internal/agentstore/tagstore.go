package agentstore

import (
	"encoding/json"
	"log"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"gorm.io/gorm"
)

// agentTagStore implements read/write access to the agent.Tags column (JSON
// text). The Registry uses it via the agent.TagStore interface to avoid
// depending on gorm directly.
type agentTagStore struct {
	db *gorm.DB
}

// NewAgentTagStore builds a tag persistence backend on top of the models.Agent table.
func NewAgentTagStore(db *gorm.DB) agent.TagStore {
	return agentTagStore{db: db}
}

// LoadTags reads the persisted tags; returns (nil, false) when there is no record or parsing fails.
func (s agentTagStore) LoadTags(agentID string) ([]string, bool) {
	if s.db == nil {
		return nil, false
	}
	var rec models.Agent
	// Find does not produce ErrRecordNotFound; a hit is decided by whether the primary key is zero
	s.db.Select("id", "tags").Where("agent_id = ?", agentID).Limit(1).Find(&rec)
	if rec.ID == 0 || rec.Tags == "" {
		return nil, false
	}
	var tags []string
	if err := json.Unmarshal([]byte(rec.Tags), &tags); err != nil {
		log.Printf("[TagStore] Failed to parse tags for %s: %v", agentID, err)
		return nil, false
	}
	return tags, true
}

// SaveTags persists tags: creates a row when absent (also filling in the
// hostname/ip metadata along the way), updates when present.
// Empty tags are persisted as "[]" so the clear semantics round-trips.
func (s agentTagStore) SaveTags(agentID, hostname, ip string, tags []string) error {
	if s.db == nil {
		return nil
	}
	if tags == nil {
		tags = []string{}
	}
	// MarshalJSON on []string always succeeds; err can never be non-nil (no custom type is involved)
	payload, _ := json.Marshal(tags)

	var rec models.Agent
	s.db.Select("id").Where("agent_id = ?", agentID).Limit(1).Find(&rec)
	if rec.ID == 0 {
		return s.db.Create(&models.Agent{
			AgentID:  agentID,
			Hostname: hostname,
			IP:       ip,
			Status:   "offline",
			Tags:     string(payload),
		}).Error
	}
	return s.db.Model(&models.Agent{}).Where("id = ?", rec.ID).Updates(map[string]any{
		"tags":     string(payload),
		"hostname": hostname,
		"ip":       ip,
	}).Error
}
