package agent

// Capability System (ADR: Capability System):
// - The server holds a unified capability vocabulary; the capability set
//   reported via agent.register is held in memory by the Registry and
//   persisted via CapabilityStore (isomorphic with Tags; the Registry does
//   not depend on gorm).
// - Reported unknown capabilities are still stored and displayed (the
//   registry UI can mark them unverified); in-vocabulary matching is only
//   enforced when a workflow step declares requires.
// - New capability vocabulary must be registered in this table before it can
//   be used in requires.

// KnownCapabilities is the capability vocabulary recognized by the server.
var KnownCapabilities = map[string]bool{
	"screen.capture":      true,
	"screen.stream":       true,
	"screen.listMonitors": true,
	"input.mouse":         true,
	"input.keyboard":      true,
	"input.touch":         true,
	"window.enumerate":    true,
	"window.activate":     true,
	"process.spawn":       true,
	"vision.image":        true,
	"vision.color":        true,
	"ocr":                 true,
	"ml.onnx":             true,
}

// CapabilityStore is the capability-set persistence interface (implemented by
// the DB layer, see agentstore.NewAgentCapabilityStore).
// Isomorphic with TagStore: the Registry only depends on the interface, and
// all DB IO runs outside locks.
type CapabilityStore interface {
	// LoadCapabilities returns the persisted capability set; (nil, false) means no record or parse failure.
	LoadCapabilities(agentID string) ([]string, bool)
	// SaveCapabilities persists the capability set (creates a row when absent, updates when present).
	SaveCapabilities(agentID string, caps []string) error
}
