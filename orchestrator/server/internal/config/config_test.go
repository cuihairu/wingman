package config

import (
	"os"
	"path/filepath"
	"testing"
)

const testSecret = "0123456789abcdef0123456789abcdef"

func TestLoadDefaults(t *testing.T) {
	t.Setenv("WINGMAN_JWT_SECRET", testSecret)
	for _, key := range []string{"WINGMAN_HOST", "WINGMAN_PORT", "WINGMAN_DB_PATH", "WINGMAN_STATIC_DIR", "WINGMAN_AGENT_ADDR", "WINGMAN_SCRIPTS_DIR", "WINGMAN_CORS_ORIGINS", "WINGMAN_VAULT_PROVIDER"} {
		t.Setenv(key, "")
	}

	cfg, err := Load()
	if err != nil {
		t.Fatalf("load: %v", err)
	}
	if cfg.Host != "127.0.0.1" || cfg.Port != 9527 || cfg.AgentAddr != "127.0.0.1:8888" {
		t.Errorf("unexpected defaults: %+v", cfg)
	}
	if cfg.VaultProvider != "local" {
		t.Errorf("vault provider default should be local, got %q", cfg.VaultProvider)
	}
	if cfg.JWTSecret != testSecret {
		t.Errorf("jwt secret not loaded")
	}
	if cfg.CORSOrigins != nil {
		t.Errorf("expected nil CORS origins, got %v", cfg.CORSOrigins)
	}
	abs, err := filepath.Abs("./scripts")
	if err != nil {
		t.Fatal(err)
	}
	if cfg.ScriptsDir != filepath.Clean(abs) {
		t.Errorf("scripts dir should be abs+clean: got %q want %q", cfg.ScriptsDir, filepath.Clean(abs))
	}
}

func TestLoadOverrides(t *testing.T) {
	t.Setenv("WINGMAN_JWT_SECRET", testSecret)
	t.Setenv("WINGMAN_HOST", "localhost")
	t.Setenv("WINGMAN_PORT", "9000")
	t.Setenv("WINGMAN_CORS_ORIGINS", " http://a.com , ,https://b.com ")

	cfg, err := Load()
	if err != nil {
		t.Fatalf("load: %v", err)
	}
	if cfg.Host != "localhost" || cfg.Port != 9000 {
		t.Errorf("overrides not applied: %+v", cfg)
	}
	if len(cfg.CORSOrigins) != 2 || cfg.CORSOrigins[0] != "http://a.com" || cfg.CORSOrigins[1] != "https://b.com" {
		t.Errorf("CORS origins parsing failed: %v", cfg.CORSOrigins)
	}
}

// TestLoadAgentTokens agent registration token whitelist parsing: multiple tokens /
// whitespace filtering / nil when unset (auth disabled). docs/agent-token-auth-design.md §3.
func TestLoadAgentTokens(t *testing.T) {
	t.Setenv("WINGMAN_JWT_SECRET", testSecret)

	t.Setenv("WINGMAN_AGENT_TOKENS", " tok-a , ,tok-b ")
	cfg, err := Load()
	if err != nil {
		t.Fatalf("load: %v", err)
	}
	if len(cfg.AgentTokens) != 2 || cfg.AgentTokens[0] != "tok-a" || cfg.AgentTokens[1] != "tok-b" {
		t.Errorf("agent tokens parsing failed: %v", cfg.AgentTokens)
	}

	t.Setenv("WINGMAN_AGENT_TOKENS", " , ")
	cfg, err = Load()
	if err != nil {
		t.Fatalf("load: %v", err)
	}
	if len(cfg.AgentTokens) != 0 {
		t.Errorf("blank-only tokens should yield empty list, got %v", cfg.AgentTokens)
	}

	t.Setenv("WINGMAN_AGENT_TOKENS", "")
	os.Unsetenv("WINGMAN_AGENT_TOKENS")
	cfg, err = Load()
	if err != nil {
		t.Fatalf("load: %v", err)
	}
	if cfg.AgentTokens != nil {
		t.Errorf("unset tokens should be nil, got %v", cfg.AgentTokens)
	}
}

func TestLoadInvalidValues(t *testing.T) {
	cases := []struct {
		name string
		env  map[string]string
	}{
		{"missing secret", map[string]string{"WINGMAN_JWT_SECRET": ""}},
		{"short secret", map[string]string{"WINGMAN_JWT_SECRET": "tooshort"}},
		{"bad host", map[string]string{
			"WINGMAN_JWT_SECRET": testSecret,
			"WINGMAN_HOST":       "not-an-ip",
		}},
		{"port zero", map[string]string{
			"WINGMAN_JWT_SECRET": testSecret,
			"WINGMAN_PORT":       "0",
		}},
		{"port too large", map[string]string{
			"WINGMAN_JWT_SECRET": testSecret,
			"WINGMAN_PORT":       "65536",
		}},
		{"port negative", map[string]string{
			"WINGMAN_JWT_SECRET": testSecret,
			"WINGMAN_PORT":       "-1",
		}},
	}
	// Clear all relevant vars each round to avoid residue from the previous case
	resetKeys := []string{"WINGMAN_JWT_SECRET", "WINGMAN_HOST", "WINGMAN_PORT"}
	for _, tc := range cases {
		for _, k := range resetKeys {
			t.Setenv(k, "")
		}
		for k, v := range tc.env {
			t.Setenv(k, v)
		}
		if _, err := Load(); err == nil {
			t.Errorf("%s: expected error", tc.name)
		}
	}
}

func TestLoadInvalidPortFallsBack(t *testing.T) {
	t.Setenv("WINGMAN_JWT_SECRET", testSecret)
	t.Setenv("WINGMAN_PORT", "not-a-number")
	cfg, err := Load()
	if err != nil {
		t.Fatalf("non-numeric port should fall back: %v", err)
	}
	if cfg.Port != 9527 {
		t.Errorf("expected fallback port, got %d", cfg.Port)
	}
}

// TestLoadScriptsDirAbsFails verifies Load passes through the error when ScriptsDir
// absolutization fails.
//
// No longer uses the "delete cwd" real-filesystem trick: that behavior varies widely
// across platforms — Linux getcwd returns ENOENT after the directory is deleted,
// macOS can still reconstruct the deleted directory path, and Windows cannot delete
// the directory because the process holds a cwd handle. Instead, inject a filepathAbs
// failure, which is deterministic across platforms.
func TestLoadScriptsDirAbsFails(t *testing.T) {
	t.Setenv("WINGMAN_JWT_SECRET", testSecret)

	orig := filepathAbs
	filepathAbs = func(string) (string, error) { return "", os.ErrNotExist }
	defer func() { filepathAbs = orig }()

	if _, err := Load(); err == nil {
		t.Error("expected error when scripts dir abs resolution fails")
	}
}

func TestVaultProviderConfig(t *testing.T) {
	t.Setenv("WINGMAN_JWT_SECRET", testSecret)
	t.Setenv("WINGMAN_VAULT_PROVIDER", "stub")
	t.Setenv("WINGMAN_VAULT_LOCAL_SESSION_TTL", "5m")
	cfg, err := Load()
	if err != nil {
		t.Fatalf("load: %v", err)
	}
	if cfg.VaultProvider != "stub" {
		t.Errorf("unexpected vault provider: %q", cfg.VaultProvider)
	}
	if got := cfg.VaultProviderConfig["LOCAL_SESSION_TTL"]; got != "5m" {
		t.Errorf("provider config section: %v", cfg.VaultProviderConfig)
	}
	// The selection itself must not enter the provider config section
	if _, ok := cfg.VaultProviderConfig["PROVIDER"]; ok {
		t.Errorf("WINGMAN_VAULT_PROVIDER must not leak into the section: %v", cfg.VaultProviderConfig)
	}
}

func TestMustLoad(t *testing.T) {
	t.Setenv("WINGMAN_JWT_SECRET", testSecret)
	if cfg := MustLoad(); cfg.JWTSecret != testSecret {
		t.Error("MustLoad should return config")
	}

	t.Setenv("WINGMAN_JWT_SECRET", "")
	defer func() {
		if recover() == nil {
			t.Error("MustLoad should panic on invalid config")
		}
	}()
	MustLoad()
}

func TestAddr(t *testing.T) {
	got := Addr(Config{Host: "10.1.2.3", Port: 9999})
	if got != "10.1.2.3:9999" {
		t.Errorf("unexpected addr: %q", got)
	}
}

func TestSplitList(t *testing.T) {
	if got := splitList(""); got != nil {
		t.Errorf("empty input should return nil, got %v", got)
	}
	if got := splitList("  "); len(got) != 0 {
		t.Errorf("blank input should return empty, got %v", got)
	}
	got := splitList("a, b ,,c")
	if len(got) != 3 || got[0] != "a" || got[1] != "b" || got[2] != "c" {
		t.Errorf("unexpected split: %v", got)
	}
}
