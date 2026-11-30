package models

import "gorm.io/gorm"

// Agent persisted Agent record
type Agent struct {
	gorm.Model
	AgentID   string `gorm:"uniqueIndex;not null" json:"agentId"`
	Hostname  string `json:"hostname"`
	IP        string `json:"ip"`
	Status    string `gorm:"default:offline" json:"status"` // online/idle/busy/offline/error
	LastSeen  int64  `json:"lastSeen"`
	Resources string `gorm:"type:text" json:"-"` // JSON-serialized ResourceStats
	// Tags JSON array text (e.g. ["prod","win"]), written through/restored by the Registry via TagStore
	Tags string `gorm:"type:text" json:"-"`
	// Capabilities JSON array text (e.g. ["screen.capture","input.mouse"]),
	// reported by agent.register, written through/restored by the Registry via CapabilityStore;
	// vocabulary is in internal/agent/capabilities.go (ADR: Capability System)
	Capabilities string `gorm:"type:text" json:"-"`
}
