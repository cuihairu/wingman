package agent

import (
	"testing"
)

// TestRegistryPlatformField: the platform identifier reported by
// agent.register is written via UpdatePlatform and exported normalized by
// ToJSON (docs/android-agent-design.md section 3.3).
func TestRegistryPlatformField(t *testing.T) {
	reg, _ := newTestRegistry(t)

	// Legacy desktop agent: nothing reported -> normalized to desktop
	reg.Register("desktop-1", "win-pc", "10.0.0.1", nil)
	reg.UpdatePlatform("desktop-1", "")

	info, ok := reg.Get("desktop-1")
	if !ok {
		t.Fatal("desktop-1 should exist")
	}
	if got := info.ToJSON()["platform"]; got != "desktop" {
		t.Errorf("default platform: expected desktop, got %v", got)
	}

	// Android agent: explicitly reports android
	reg.Register("android-1", "Pixel 8", "10.0.0.2", nil)
	reg.UpdatePlatform("android-1", "android")

	info, ok = reg.Get("android-1")
	if !ok {
		t.Fatal("android-1 should exist")
	}
	if info.Platform != "android" {
		t.Errorf("Platform field: expected android, got %q", info.Platform)
	}
	if got := info.ToJSON()["platform"]; got != "android" {
		t.Errorf("ToJSON platform: expected android, got %v", got)
	}

	// UpdatePlatform for an unknown agent should be silent (no panic)
	reg.UpdatePlatform("ghost", "android")
}
