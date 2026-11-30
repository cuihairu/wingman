package vault

import (
	"fmt"
	"sort"
	"sync"

	"gorm.io/gorm"
)

// Factory constructs a provider (instantiated with its config on Activate).
type Factory func(Options) (Provider, error)

// Options are the provider construction parameters:
//   - DB the server primary database (used by the local implementation for
//     persistence; external providers may ignore it);
//   - Config this provider's config section (the WINGMAN_VAULT_<NAME>_*
//     environment variables with the common prefix stripped, as upper-case
//     key/value pairs, e.g. WINGMAN_VAULT_LOCAL_SESSION_TTL →
//     LOCAL_SESSION_TTL=30m; parsing and validation are the implementation's
//     responsibility, and an invalid value fails hard at startup).
type Options struct {
	DB     *gorm.DB
	Config map[string]string
}

var (
	regMu    sync.RWMutex
	registry = map[string]Factory{}

	actMu   sync.RWMutex
	active  Provider
	actName string
)

// Register registers a provider implementation (a same-name registration
// overwrites it, the later one wins; used during init-time or test assembly).
// An empty name/factory panics outright — the registration surface is
// compile-time assembly and must not have runtime branching.
func Register(name string, factory Factory) {
	if name == "" || factory == nil {
		panic("vault: bad provider registration")
	}
	regMu.Lock()
	defer regMu.Unlock()
	registry[name] = factory
}

// Activate instantiates and activates a provider by config name (a single
// process-wide selection). An unknown name / construction failure returns an
// error (the startup assembly site should fatal — config errors must not
// degrade silently).
func Activate(name string, opts Options) error {
	regMu.RLock()
	factory := registry[name]
	regMu.RUnlock()
	if factory == nil {
		return fmt.Errorf("vault: unknown provider %q (registered: %v)", name, Names())
	}
	p, err := factory(opts)
	if err != nil {
		return fmt.Errorf("vault: init provider %q: %w", name, err)
	}
	actMu.Lock()
	active = p
	actName = name
	actMu.Unlock()
	return nil
}

// Active returns the currently active provider; it returns nil when nothing
// is activated (not assembled at startup, or not wired in tests) — callers
// must report an explicit error on nil and never silently fall back to any
// default implementation.
func Active() Provider {
	actMu.RLock()
	defer actMu.RUnlock()
	return active
}

// ActiveName returns the currently active name (empty string when nothing is activated).
func ActiveName() string {
	actMu.RLock()
	defer actMu.RUnlock()
	return actName
}

// Names returns the registered provider names (sorted; used for startup errors and config docs).
func Names() []string {
	regMu.RLock()
	defer regMu.RUnlock()
	names := make([]string, 0, len(registry))
	for name := range registry {
		names = append(names, name)
	}
	sort.Strings(names)
	return names
}
