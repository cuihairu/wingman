package config

import (
	"fmt"
	"net"
	"os"
	"path/filepath"
	"strconv"
	"strings"
)

const (
	defaultPort       = 9527
	defaultHost       = "127.0.0.1"
	defaultDBPath     = "./data/wingman.db"
	defaultStaticDir  = "../build/dist"
	defaultAgentAddr  = "127.0.0.1:8888"
	defaultScriptsDir = "./scripts"
	// Auto-update artifacts root directory (WINGMAN_UPDATES_DIR); admin-published installers land in
	// <UpdatesDir>/<channel>/<platform>-<arch>/, with only metadata stored in DB (models.UpdateRelease).
	defaultUpdatesDir = "./data/updates"
	// Server-side storage root for assets (template images and other script companion files) (WINGMAN_ASSETS_DIR);
	// content goes to <AssetsDir>/<name>, metadata sidecars to <AssetsDir>/.meta/.
	defaultAssetsDir = "./data/assets"
	defaultGuacdAddr = "127.0.0.1:4822"
	// Default virtual drive path aligns with the volume mount in deployments/guacd/docker-compose.yml
	defaultGuacdDrivePath = "/wingman-drive"
)

type Config struct {
	Host       string
	Port       int
	DBPath     string
	StaticDir  string
	AgentAddr  string
	ScriptsDir string
	// UpdatesDir auto-update artifacts root directory (see defaultUpdatesDir).
	UpdatesDir string
	// AssetsDir server-side asset storage root directory (see defaultAssetsDir).
	AssetsDir   string
	JWTSecret   string
	CORSOrigins []string
	// AgentTokens agent registration token list (WINGMAN_AGENT_TOKENS, comma-separated).
	// Empty = agent registration auth disabled (default; backward compatible with existing deployments).
	// Design: see docs/agent-token-auth-design.md.
	AgentTokens []string
	// GuacdAddr address of the guacd protocol-translation daemon (WINGMAN_GUACD_ADDR).
	// Reverse-proxy target for the pixel surface (Guacamole remote desktop); loopback/internal
	// only, never exposed to the public internet.
	// Design: see docs/remote-gateway-guacamole-design.md §4/DG-6.
	GuacdAddr string
	// GuacdDrivePath in-container path of the RDP file-transfer virtual drive in the guacd container
	// (WINGMAN_GUACD_DRIVE_PATH). Design §15: RDP uses a device-redirection virtual drive;
	// the drive-path mount lives on the guacd-side volume, so deployment needs a matching mount.
	GuacdDrivePath string
	// GuacdRecordingPath guacd-side path of the session recording write directory
	// (WINGMAN_GUACD_RECORDING_PATH). Injected as the connect parameter recording-path.
	GuacdRecordingPath string
	// RecordingDir Go-server-side path of the session recording directory (WINGMAN_RECORDING_DIR).
	// Two mount points (possibly different container paths) into the same host volume as GuacdRecordingPath.
	// Only when both are non-empty are record=true tickets and the recording lookup API allowed;
	// empty = recording disabled.
	RecordingDir string
	// VaultProvider vault provider (WINGMAN_VAULT_PROVIDER, default
	// local = self-hosted local encrypted implementation). See the internal/vault registry for
	// options; unknown values exit with an error when vault.Activate runs at startup — no silent fallback.
	VaultProvider string
	// VaultProviderConfig per-provider config section: upper-case key-value pairs of WINGMAN_VAULT_<NAME>_*
	// environment variables stripped of the common prefix (e.g. WINGMAN_VAULT_LOCAL_SESSION_TTL →
	// LOCAL_SESSION_TTL). Values are passed through verbatim; each provider parses/validates them itself.
	VaultProviderConfig map[string]string
}

// filepathAbs indirectly references filepath.Abs through a variable so tests can inject failure scenarios
// (platform-specific behaviors such as an unavailable cwd cannot be reproduced reliably across platforms).
var filepathAbs = filepath.Abs

func Load() (Config, error) {
	cfg := Config{
		Host:                getenv("WINGMAN_HOST", defaultHost),
		Port:                getenvInt("WINGMAN_PORT", defaultPort),
		DBPath:              getenv("WINGMAN_DB_PATH", defaultDBPath),
		StaticDir:           getenv("WINGMAN_STATIC_DIR", defaultStaticDir),
		AgentAddr:           getenv("WINGMAN_AGENT_ADDR", defaultAgentAddr),
		ScriptsDir:          getenv("WINGMAN_SCRIPTS_DIR", defaultScriptsDir),
		UpdatesDir:          getenv("WINGMAN_UPDATES_DIR", defaultUpdatesDir),
		AssetsDir:           getenv("WINGMAN_ASSETS_DIR", defaultAssetsDir),
		JWTSecret:           os.Getenv("WINGMAN_JWT_SECRET"),
		CORSOrigins:         splitList(os.Getenv("WINGMAN_CORS_ORIGINS")),
		AgentTokens:         splitList(os.Getenv("WINGMAN_AGENT_TOKENS")),
		GuacdAddr:           getenv("WINGMAN_GUACD_ADDR", defaultGuacdAddr),
		GuacdDrivePath:      getenv("WINGMAN_GUACD_DRIVE_PATH", defaultGuacdDrivePath),
		GuacdRecordingPath:  getenv("WINGMAN_GUACD_RECORDING_PATH", ""),
		RecordingDir:        getenv("WINGMAN_RECORDING_DIR", ""),
		VaultProvider:       getenv("WINGMAN_VAULT_PROVIDER", "local"),
		VaultProviderConfig: vaultProviderConfig(),
	}

	if cfg.JWTSecret == "" {
		return cfg, fmt.Errorf("WINGMAN_JWT_SECRET is required")
	}
	if len(cfg.JWTSecret) < 32 {
		return cfg, fmt.Errorf("WINGMAN_JWT_SECRET must be at least 32 characters")
	}
	if net.ParseIP(cfg.Host) == nil && cfg.Host != "localhost" {
		return cfg, fmt.Errorf("invalid WINGMAN_HOST: %s", cfg.Host)
	}
	if cfg.Port <= 0 || cfg.Port > 65535 {
		return cfg, fmt.Errorf("invalid WINGMAN_PORT: %d", cfg.Port)
	}

	absScriptsDir, err := filepathAbs(cfg.ScriptsDir)
	if err != nil {
		return cfg, err
	}
	cfg.ScriptsDir = filepath.Clean(absScriptsDir)

	return cfg, nil
}

func MustLoad() Config {
	cfg, err := Load()
	if err != nil {
		panic(err)
	}
	return cfg
}

func Addr(cfg Config) string {
	return fmt.Sprintf("%s:%d", cfg.Host, cfg.Port)
}

// vaultProviderConfig collects per-provider config sections: upper-case key-value pairs of
// WINGMAN_VAULT_<NAME>_* environment variables stripped of the common prefix (e.g.
// WINGMAN_VAULT_LOCAL_SESSION_TTL → LOCAL_SESSION_TTL); the selector WINGMAN_VAULT_PROVIDER
// itself is excluded. Values are passed through verbatim; parsing and validation are the
// provider implementation's responsibility.
func vaultProviderConfig() map[string]string {
	const prefix = "WINGMAN_VAULT_"
	out := map[string]string{}
	for _, kv := range os.Environ() {
		key, value, found := strings.Cut(kv, "=")
		if !found || !strings.HasPrefix(key, prefix) || key == "WINGMAN_VAULT_PROVIDER" {
			continue
		}
		out[key[len(prefix):]] = value
	}
	return out
}

func getenv(key, fallback string) string {
	if value := os.Getenv(key); value != "" {
		return value
	}
	return fallback
}

func getenvInt(key string, fallback int) int {
	value := os.Getenv(key)
	if value == "" {
		return fallback
	}
	parsed, err := strconv.Atoi(value)
	if err != nil {
		return fallback
	}
	return parsed
}

func splitList(value string) []string {
	if value == "" {
		return nil
	}
	parts := strings.Split(value, ",")
	result := make([]string, 0, len(parts))
	for _, part := range parts {
		trimmed := strings.TrimSpace(part)
		if trimmed != "" {
			result = append(result, trimmed)
		}
	}
	return result
}
