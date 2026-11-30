package agent

import (
	"encoding/json"
	"log"
	"strings"
	"sync"
	"time"

	ws "github.com/cuihaitao/wingman/orchestrator/server/pkg/websocket"
)

// AgentConn abstracts a TCP connection used to send commands to an agent.
type AgentConn interface {
	SendCommand(method string, data map[string]any) (map[string]any, error)
	// SendCommandWithTimeout sends a command with a timeout. A timeout of 0 means wait indefinitely.
	SendCommandWithTimeout(method string, data map[string]any, timeout time.Duration) (map[string]any, error)
}

// LinkHealth is the agent↔orchestrator link quality statistics.
// The runtime reports its own view of connection truth in agent.heartbeat (reconnects/drops/
// disconnect reason/session duration); the server adds the measured heartbeatAgeMs
// (milliseconds since the last heartbeat) for the front-end to judge link health.
type LinkHealth struct {
	// Reconnects is the cumulative number of successful reconnects since process start
	// (the initial connection is not counted)
	Reconnects int `json:"reconnects"`
	// Dropped is the cumulative number of drops caused by a full outbox during disconnection
	Dropped int `json:"dropped"`
	// OutboxPending is the number of messages waiting to be flushed in the current disconnect buffer
	OutboxPending int `json:"outboxPending"`
	// LastDisconnectReason is the most recent disconnect reason (retained after a successful
	// reconnect for traceability)
	LastDisconnectReason string `json:"lastDisconnectReason"`
	// SessionUptimeMs is the duration of the current connection (milliseconds)
	SessionUptimeMs int64 `json:"sessionUptimeMs"`
}

// AgentInfo is the in-memory Agent information.
type AgentInfo struct {
	AgentID   string
	Hostname  string
	IP        string
	Status    AgentStatus
	Resources ResourceStats
	Link      LinkHealth
	LastSeen  time.Time
	Client    AgentConn
	Tags      []string
	// Platform is the device platform (android/desktop/...), reported via agent.register;
	// an empty value is treated as desktop (older desktop agents do not report it).
	// See docs/android-agent-design.md §3.3.
	Platform string
	// Capabilities is the device capability set (reported via agent.register, ADR: Capability
	// System); see capabilities.go for the vocabulary, unknown entries are stored/displayed as-is.
	Capabilities []string
}

// TagStore is the agent tag persistence interface (implemented by the DB layer; Registry does
// not depend directly on gorm).
type TagStore interface {
	// LoadTags returns persisted tags; (nil, false) means no record or a parse failure.
	LoadTags(agentID string) ([]string, bool)
	// SaveTags persists tags (creates a row if none exists, also filling in hostname/ip metadata).
	SaveTags(agentID, hostname, ip string, tags []string) error
}

// Registry is the in-memory Agent registry.
// It implements the AgentRegistrar interface.
type Registry struct {
	agents    map[string]*AgentInfo
	mu        sync.RWMutex
	hub       *ws.Hub
	heartbeat time.Duration
	// tagStore is the optional tag persistence backend, injected via SetTagStore; all reads
	// and writes are protected by mu.
	tagStore TagStore
	// capabilityStore is the optional capability persistence backend, injected via
	// SetCapabilityStore; structurally the same as tagStore (Registry does not depend on gorm;
	// all DB IO happens outside the lock).
	capabilityStore CapabilityStore
	// checkInterval is the heartbeat check period (30s by default); tests may shorten it to
	// trigger the ticker branch.
	checkInterval time.Duration
	stopCh        chan struct{}
	stopOnce      sync.Once
}

// NewRegistry creates an Agent registry.
func NewRegistry(hub *ws.Hub) *Registry {
	return &Registry{
		agents:        make(map[string]*AgentInfo),
		hub:           hub,
		heartbeat:     90 * time.Second,
		checkInterval: 30 * time.Second,
		stopCh:        make(chan struct{}),
	}
}

// SetTagStore injects the tag persistence backend (called once at startup, idempotent).
func (r *Registry) SetTagStore(store TagStore) {
	r.mu.Lock()
	defer r.mu.Unlock()
	r.tagStore = store
}

// tagStoreRef takes the tagStore reference outside the lock to avoid holding the lock during
// DB IO.
func (r *Registry) tagStoreRef() TagStore {
	r.mu.RLock()
	defer r.mu.RUnlock()
	return r.tagStore
}

// SetCapabilityStore injects the capability persistence backend (called once at startup,
// idempotent).
func (r *Registry) SetCapabilityStore(store CapabilityStore) {
	r.mu.Lock()
	defer r.mu.Unlock()
	r.capabilityStore = store
}

// capabilityStoreRef takes the capabilityStore reference outside the lock to avoid holding the
// lock during DB IO.
func (r *Registry) capabilityStoreRef() CapabilityStore {
	r.mu.RLock()
	defer r.mu.RUnlock()
	return r.capabilityStore
}

// Register registers an Agent (implements the AgentRegistrar interface).
// The conn argument can be any type implementing SendCommand.
// Tag/capability restoration: an existing in-memory entry (reconnect) keeps its in-memory
// values; otherwise values are loaded from the persistence backend (DB) so they survive a
// server restart. All DB IO happens outside the lock.
func (r *Registry) Register(agentID, hostname, ip string, conn any) {
	// Load persisted tags and capabilities outside the lock (skipped when store is nil)
	var restored []string
	if store := r.tagStoreRef(); store != nil {
		if tags, ok := store.LoadTags(agentID); ok {
			restored = tags
		}
	}
	var restoredCaps []string
	if store := r.capabilityStoreRef(); store != nil {
		if caps, ok := store.LoadCapabilities(agentID); ok {
			restoredCaps = caps
		}
	}

	r.mu.Lock()
	defer r.mu.Unlock()

	info := &AgentInfo{
		AgentID:      agentID,
		Hostname:     hostname,
		IP:           ip,
		Status:       StatusOnline,
		LastSeen:     time.Now(),
		Tags:         restored,
		Capabilities: restoredCaps,
	}
	if existing, ok := r.agents[agentID]; ok {
		info.Resources = existing.Resources
		info.Tags = existing.Tags                 // keep in-memory tags on reconnect, don't overwrite with stale DB values
		info.Capabilities = existing.Capabilities // same
	}
	// Try to convert conn to AgentConn
	if ac, ok := conn.(AgentConn); ok {
		info.Client = ac
	}

	r.agents[agentID] = info

	log.Printf("[Registry] Agent registered: %s (%s@%s)", agentID, hostname, ip)

	r.hub.BroadcastAgentEvent("connected", map[string]any{
		"agentId":  agentID,
		"hostname": hostname,
		"ip":       ip,
		"status":   string(StatusOnline),
		"tags":     info.Tags,
		"lastSeen": info.LastSeen.UnixMilli(),
	})
}

// Unregister unregisters an Agent.
func (r *Registry) Unregister(agentID string) {
	r.mu.Lock()
	defer r.mu.Unlock()

	if info, ok := r.agents[agentID]; ok {
		info.Status = StatusOffline
		log.Printf("[Registry] Agent unregistered: %s", agentID)

		r.hub.BroadcastAgentEvent("disconnected", map[string]any{
			"agentId":  agentID,
			"hostname": info.Hostname,
			"status":   string(StatusOffline),
		})
	}
}

// UpdateStatus updates an Agent's status and resources (implements the AgentRegistrar
// interface). status is a string such as "online"/"offline"; resources is any (either a
// ResourceStats or a map).
func (r *Registry) UpdateStatus(agentID string, status string, resources any) {
	r.mu.Lock()
	defer r.mu.Unlock()

	info, ok := r.agents[agentID]
	if !ok {
		return
	}

	if status != "" {
		info.Status = AgentStatus(status)
	}
	if resources != nil {
		// Try to parse as ResourceStats
		resBytes, err := json.Marshal(resources)
		if err == nil {
			var rs ResourceStats
			if json.Unmarshal(resBytes, &rs) == nil {
				info.Resources = rs
			}
		}
	}
	info.LastSeen = time.Now()

	r.hub.BroadcastAgentEvent("status_changed", map[string]any{
		"agentId":   agentID,
		"hostname":  info.Hostname,
		"ip":        info.IP,
		"status":    string(info.Status),
		"resources": info.Resources,
		"link":      info.Link,
		"lastSeen":  info.LastSeen.UnixMilli(),
	})
}

// UpdateHeartbeat updates the heartbeat timestamp.
func (r *Registry) UpdateHeartbeat(agentID string) {
	r.mu.Lock()
	defer r.mu.Unlock()

	if info, ok := r.agents[agentID]; ok {
		info.LastSeen = time.Now()
	}
}

// UpdateLinkHealth parses the link statistics carried in agent.heartbeat into the registry.
// Parsing is lenient: missing or wrongly typed fields keep their existing values and do not
// cause the heartbeat to be rejected.
func (r *Registry) UpdateLinkHealth(agentID string, raw map[string]any) {
	if raw == nil {
		return
	}
	r.mu.Lock()
	defer r.mu.Unlock()

	info, ok := r.agents[agentID]
	if !ok {
		return
	}
	if v, ok := toInt(raw["reconnects"]); ok {
		info.Link.Reconnects = v
	}
	if v, ok := toInt(raw["dropped"]); ok {
		info.Link.Dropped = v
	}
	if v, ok := toInt(raw["outboxPending"]); ok {
		info.Link.OutboxPending = v
	}
	if v, ok := raw["lastDisconnectReason"].(string); ok {
		info.Link.LastDisconnectReason = v
	}
	if v, ok := toInt64(raw["sessionUptimeMs"]); ok {
		info.Link.SessionUptimeMs = v
	}
}

// toInt is a lenient integer parser (JSON numbers are float64 on the Go side)
func toInt(value any) (int, bool) {
	switch v := value.(type) {
	case float64:
		return int(v), true
	case int:
		return v, true
	case int64:
		return int(v), true
	case json.Number:
		n, err := v.Int64()
		if err != nil {
			return 0, false
		}
		return int(n), true
	}
	return 0, false
}

// toInt64 is a lenient 64-bit integer parser
func toInt64(value any) (int64, bool) {
	switch v := value.(type) {
	case float64:
		return int64(v), true
	case int:
		return int64(v), true
	case int64:
		return v, true
	case json.Number:
		n, err := v.Int64()
		if err != nil {
			return 0, false
		}
		return n, true
	}
	return 0, false
}

// SetTags sets an Agent's tags (groups), returning whether the agent was found.
// After updating memory, it writes through to TagStore for persistence; DB failures are only
// logged (memory is the runtime source of truth and will be rewritten on the next SetTags).
func (r *Registry) SetTags(agentID string, tags []string) bool {
	// Deduplicate + trim whitespace
	seen := map[string]bool{}
	cleaned := make([]string, 0, len(tags))
	for _, t := range tags {
		t = strings.TrimSpace(t)
		if t == "" || seen[t] {
			continue
		}
		seen[t] = true
		cleaned = append(cleaned, t)
	}

	r.mu.Lock()
	info, ok := r.agents[agentID]
	if !ok {
		r.mu.Unlock()
		return false
	}
	info.Tags = cleaned
	hostname, ip := info.Hostname, info.IP

	r.hub.BroadcastAgentEvent("status_changed", map[string]any{
		"agentId":  agentID,
		"hostname": info.Hostname,
		"ip":       info.IP,
		"status":   string(info.Status),
		"tags":     info.Tags,
		"lastSeen": info.LastSeen.UnixMilli(),
	})
	r.mu.Unlock()

	// Persist outside the lock
	if store := r.tagStoreRef(); store != nil {
		if err := store.SaveTags(agentID, hostname, ip, cleaned); err != nil {
			log.Printf("[Registry] Failed to persist tags for %s: %v", agentID, err)
		}
	}
	return true
}

// Get returns the specified Agent.
func (r *Registry) Get(agentID string) (*AgentInfo, bool) {
	r.mu.RLock()
	defer r.mu.RUnlock()

	info, ok := r.agents[agentID]
	if !ok {
		return nil, false
	}
	cp := *info
	return &cp, true
}

// List lists all Agents.
func (r *Registry) List() []*AgentInfo {
	r.mu.RLock()
	defer r.mu.RUnlock()

	result := make([]*AgentInfo, 0, len(r.agents))
	for _, info := range r.agents {
		cp := *info
		result = append(result, &cp)
	}
	return result
}

// GetClient returns an Agent's TCP connection.
func (r *Registry) GetClient(agentID string) (AgentConn, bool) {
	r.mu.RLock()
	defer r.mu.RUnlock()

	info, ok := r.agents[agentID]
	if !ok || info.Client == nil {
		return nil, false
	}
	return info.Client, true
}

// SetClient sets an Agent's TCP connection (implements the AgentRegistrar interface).
func (r *Registry) SetClient(agentID string, conn any) {
	r.mu.Lock()
	defer r.mu.Unlock()

	if info, ok := r.agents[agentID]; ok {
		if ac, ok := conn.(AgentConn); ok {
			info.Client = ac
		}
	}
}

// UpdatePlatform records the platform identifier reported via agent.register (implements the
// AgentRegistrar interface). Every reconnect re-reports it with register, so simply overwrite
// it here.
func (r *Registry) UpdatePlatform(agentID string, platform string) {
	r.mu.Lock()
	defer r.mu.Unlock()

	if info, ok := r.agents[agentID]; ok {
		info.Platform = platform
	}
}

// UpdateCapabilities records the capability set reported via agent.register (ADR: Capability
// System). Every reconnect re-reports it with register, so simply overwrite; unknown
// capabilities are stored as-is (the UI marks them unverified via unknownCapabilities).
// The write-through persistence happens outside the lock; failures are only logged.
func (r *Registry) UpdateCapabilities(agentID string, caps []string) {
	if caps == nil {
		caps = []string{}
	}
	r.mu.Lock()
	info, ok := r.agents[agentID]
	if ok {
		info.Capabilities = caps
	}
	r.mu.Unlock()

	if store := r.capabilityStoreRef(); store != nil {
		if err := store.SaveCapabilities(agentID, caps); err != nil {
			log.Printf("[Registry] Failed to persist capabilities for %s: %v", agentID, err)
		}
	}
}

// StartHeartbeatCheck starts heartbeat checking.
func (r *Registry) StartHeartbeatCheck() {
	r.mu.RLock()
	interval := r.checkInterval
	r.mu.RUnlock()
	if interval <= 0 {
		interval = 30 * time.Second
	}
	ticker := time.NewTicker(interval)
	defer ticker.Stop()

	for {
		select {
		case <-ticker.C:
			r.checkHeartbeats()
		case <-r.stopCh:
			return
		}
	}
}

// Stop stops the registry.
func (r *Registry) Stop() {
	r.stopOnce.Do(func() {
		close(r.stopCh)
	})
}

// SetHeartbeatTimeout adjusts the heartbeat timeout threshold (d must be positive). Mainly used
// by integration tests to shorten the wait window.
func (r *Registry) SetHeartbeatTimeout(d time.Duration) {
	if d <= 0 {
		return
	}
	r.mu.Lock()
	defer r.mu.Unlock()
	r.heartbeat = d
}

// CheckHeartbeatsNow runs one heartbeat check immediately without waiting for the timer. Mainly
// used by integration tests to trigger it.
func (r *Registry) CheckHeartbeatsNow() {
	r.checkHeartbeats()
}

// checkHeartbeats checks for heartbeat timeouts.
func (r *Registry) checkHeartbeats() {
	r.mu.Lock()
	defer r.mu.Unlock()

	now := time.Now()
	for _, info := range r.agents {
		if info.Status != StatusOffline && now.Sub(info.LastSeen) > r.heartbeat {
			log.Printf("[Registry] Agent heartbeat timeout: %s (last seen: %v)", info.AgentID, info.LastSeen)
			info.Status = StatusOffline

			r.hub.BroadcastAgentEvent("disconnected", map[string]any{
				"agentId":  info.AgentID,
				"hostname": info.Hostname,
				"status":   string(StatusOffline),
				"reason":   "heartbeat_timeout",
			})
		}
	}
}

// ToJSON serializes AgentInfo into the format needed by the front-end.
// heartbeatAgeMs is the server-measured milliseconds since the last heartbeat; approaching the
// heartbeat timeout threshold indicates a link problem.
func (info *AgentInfo) ToJSON() map[string]any {
	tags := info.Tags
	if tags == nil {
		tags = []string{}
	}
	// Capabilities and the unknown-capability marker (ADR: Capability System): reported entries
	// outside the vocabulary are displayed as-is and marked unverified by the UI, with no
	// server-side filtering.
	caps := info.Capabilities
	if caps == nil {
		caps = []string{}
	}
	unknown := make([]string, 0, len(caps))
	for _, c := range caps {
		if !KnownCapabilities[c] {
			unknown = append(unknown, c)
		}
	}
	link := map[string]any{
		"reconnects":           info.Link.Reconnects,
		"dropped":              info.Link.Dropped,
		"outboxPending":        info.Link.OutboxPending,
		"lastDisconnectReason": info.Link.LastDisconnectReason,
		"sessionUptimeMs":      info.Link.SessionUptimeMs,
		"heartbeatAgeMs":       time.Since(info.LastSeen).Milliseconds(),
	}
	// Platform normalization: unreported (older desktop agents) is displayed as desktop
	platform := info.Platform
	if platform == "" {
		platform = "desktop"
	}
	return map[string]any{
		"agentId":             info.AgentID,
		"hostname":            info.Hostname,
		"ip":                  info.IP,
		"status":              string(info.Status),
		"platform":            platform,
		"resources":           info.Resources,
		"link":                link,
		"lastSeen":            info.LastSeen.UnixMilli(),
		"currentTask":         "",
		"tags":                tags,
		"capabilities":        caps,
		"unknownCapabilities": unknown,
	}
}
