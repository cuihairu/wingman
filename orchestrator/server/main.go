// @title           Wingman Orchestrator API
// @version         1.0
// @description     Wingman remote control orchestrator HTTP API (auth / RBAC / agent / script / workflow / messages / settings).
// @description     Architecture constraint: Dashboard and remote clients connect only to this server, never directly to runtime.
// @host            localhost:9527
// @BasePath        /api
// @securityDefinitions.apikey BearerAuth
// @in header
// @name Authorization
// @description "Bearer <JWT>" (obtained via POST /api/v1/auth/login)
package main

import (
	"context"
	"errors"
	"fmt"
	"log"
	"net/http"
	"os"
	"os/signal"
	"syscall"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/agentstore"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/config"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/handlers"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/rbac"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/remoteticket"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/vault"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/workflow"
	"github.com/cuihaitao/wingman/orchestrator/server/pkg/websocket"
	"github.com/gin-gonic/gin"
	"gorm.io/driver/sqlite"
	"gorm.io/gorm"
)

func main() {
	if err := run(); err != nil {
		log.Fatalf("server exited with error: %v", err)
	}
}

// seedRBAC seeds built-in RBAC roles/permissions (package-level variable so tests can inject failure scenarios).
var seedRBAC = rbac.Seed

// processStartedAt process start time (baseline for the uptime metric).
var processStartedAt = time.Now()

// run assembles and starts the whole orchestrator. Extracted from main so tests can cover:
// configuration/database/migration failures and port conflicts return errors instead of exiting the process.
// Gin middleware and all route registration are centralized in handlers.RegisterRoutes.
func run() error {
	cfg, err := config.Load()
	if err != nil {
		return fmt.Errorf("invalid configuration: %w", err)
	}

	if err := os.MkdirAll("./data", 0755); err != nil {
		return fmt.Errorf("failed to create data directory: %w", err)
	}

	// Auto-update artifacts root directory (where admin publishes releases, ROADMAP M8.1)
	if err := os.MkdirAll(cfg.UpdatesDir, 0755); err != nil {
		return fmt.Errorf("failed to create updates directory: %w", err)
	}

	db, err := gorm.Open(sqlite.Open(cfg.DBPath), &gorm.Config{})
	if err != nil {
		return fmt.Errorf("failed to connect database: %w", err)
	}

	if err := models.AutoMigrate(db); err != nil {
		return fmt.Errorf("failed to migrate database: %w", err)
	}

	authHandler := handlers.NewAuthHandler(db)
	authHandler.InitAdmin()

	// Seed built-in RBAC roles/permissions
	if err := seedRBAC(db); err != nil {
		log.Printf("Failed to seed RBAC: %v", err)
	}

	wsHub := websocket.NewHub()
	go wsHub.Run()

	// Agent registry
	registry := agent.NewRegistry(wsHub)
	registry.SetTagStore(agentstore.NewAgentTagStore(db))
	registry.SetCapabilityStore(agentstore.NewAgentCapabilityStore(db))
	go registry.StartHeartbeatCheck()

	// TCP Frame Listener (accepts runtime outbound connections)
	// Note: cfg.AgentAddr is the listening address for runtime connections,
	// not a target address for dialing (deprecated old approach).
	frameListener := agent.NewFrameListener(registry, wsHub)
	// agent registration token auth (WINGMAN_AGENT_TOKENS; empty = disabled;
	// docs/agent-token-auth-design.md §3)
	frameListener.SetAgentTokens(cfg.AgentTokens)
	// per-agent token DB source (A3-P2 security evolution; docs/agent-token-auth-design.md §6.2) —
	// coexists with the env allowlist as two sources: a match in either grants access;
	// clearing env leaves pure DB-based management mode
	frameListener.SetTokenStore(agent.NewTokenStore(db))
	agentListenAddr := cfg.AgentAddr
	go func() {
		if err := frameListener.Start(agentListenAddr); err != nil {
			log.Printf("[FrameListener] Failed to start: %v (runtime outbound connection disabled)", err)
		}
	}()

	// Script output persistence callback
	frameListener.SetScriptOutputHandler(func(agentID string, data map[string]any) {
		scriptID, _ := data["scriptId"].(string)
		message, _ := data["message"].(string)
		level, _ := data["level"].(string)
		if level == "" {
			level = "info"
		}
		db.Create(&models.ExecutionLog{
			ScriptID: scriptID,
			Output:   message,
			Level:    level,
		})
	})

	// Workflow engine
	wfEngine := workflow.NewEngine(db, registry, wsHub, cfg.ScriptsDir)

	// Pixel-surface ticket manager + Guacamole gateway (remote desktop translated via guacd;
	// docs/remote-gateway-guacamole-design.md §4/DG-6). Session recording lookup reads
	// from the shared volume directory (design §16); if either recording path is unconfigured,
	// the handler returns 501.
	desktopTickets := remoteticket.NewManager()
	defer desktopTickets.Stop()
	guacamoleHandler := handlers.NewGuacamoleHandler(db, registry, desktopTickets,
		cfg.GuacdAddr, cfg.GuacdDrivePath, cfg.GuacdRecordingPath, cfg.RecordingDir)
	recordingsHandler := handlers.NewRecordingsHandler(db, cfg.RecordingDir)
	// Session audit reports (design §11 P1): same DB as the gateway, which writes the terminal row when a session ends
	remoteSessionsHandler := handlers.NewRemoteSessionHandler(db)
	// File-operation audit reporting (design §15.1): same DB as the gateway; ticket-to-session resolution uses the gateway snapshot
	fileOpsHandler := handlers.NewRemoteFileOpsHandler(db, guacamoleHandler)
	// Vault provider setup (WINGMAN_VAULT_PROVIDER, default local): configuration
	// selects the implementation; business code only depends on vault.Active(), so
	// switching implementations needs no business-code changes. Unknown names or
	// construction failures abort startup — no silent fallback.
	if err := vault.Activate(cfg.VaultProvider, vault.Options{DB: db, Config: cfg.VaultProviderConfig}); err != nil {
		return fmt.Errorf("init vault provider: %w", err)
	}
	// Vault (encrypted storage of remote credentials + quick connect): the master
	// password derives a KEK that wraps a per-user DEK, held in memory while unlocked
	// (see header comment in models/vault.go)
	vaultHandler := handlers.NewVaultHandler(db)

	// The Gin engine and all routes (middleware/static assets/API) are assembled centrally by the handlers package
	r := gin.New()
	handlers.RegisterRoutes(r, handlers.RouterDeps{
		DB:             db,
		Registry:       registry,
		WsHub:          wsHub,
		TeamManager:    frameListener.GetTeamManager(),
		WfEngine:       wfEngine,
		AuthHandler:    authHandler,
		Guacamole:      guacamoleHandler,
		Recordings:     recordingsHandler,
		RemoteSessions: remoteSessionsHandler,
		FileOps:        fileOpsHandler,
		Vault:          vaultHandler,
		ScriptsDir:     cfg.ScriptsDir,
		AssetsDir:      cfg.AssetsDir,
		StaticDir:      cfg.StaticDir,
		UpdatesDir:     cfg.UpdatesDir,
		ProcessStart:   processStartedAt,
	})

	addr := config.Addr(cfg)
	log.Printf("Server starting on http://%s", addr)

	srv := &http.Server{Addr: addr, Handler: r}

	// Signal-driven graceful shutdown: SIGTERM/SIGINT triggers a drain rather than an immediate process exit.
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()

	errCh := make(chan error, 1)
	go func() {
		if err := srv.ListenAndServe(); err != nil && !errors.Is(err, http.ErrServerClosed) {
			errCh <- err
			return
		}
		errCh <- nil
	}()

	return waitHTTPServer(ctx, srv, errCh, frameListener, registry, db)
}

// waitHTTPServer blocks until the HTTP server ends (startup failure) or an exit signal arrives,
// performs the corresponding shutdown flow, and returns run()'s final error (extracted as a
// separate function so tests can cover each branch).
func waitHTTPServer(ctx context.Context, srv *http.Server, errCh <-chan error, frameListener *agent.FrameListener, registry *agent.Registry, db *gorm.DB) error {
	select {
	case err := <-errCh:
		// HTTP startup failure (e.g. port in use): clean up already-started background components, then return the error.
		shutdownComponents(frameListener, registry, db)
		if err != nil {
			return fmt.Errorf("failed to start server: %w", err)
		}
		return nil

	case <-ctx.Done():
		// SIGTERM/SIGINT: first gracefully drain in-flight HTTP requests (with a timeout), then stop components.
		log.Printf("Shutdown signal received, draining HTTP connections...")
		shutdownCtx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
		defer cancel()
		if err := srv.Shutdown(shutdownCtx); err != nil {
			log.Printf("HTTP server shutdown incomplete: %v", err)
		}
		shutdownComponents(frameListener, registry, db)
		log.Printf("Server exited gracefully")
		return nil
	}
}

// shutdownComponents stops background components in reverse dependency order and releases the DB connection.
// Each component's Stop is guarded by sync.Once, so repeated calls are safe.
func shutdownComponents(frameListener *agent.FrameListener, registry *agent.Registry, db *gorm.DB) {
	frameListener.Stop()
	registry.Stop()
	if sqlDB, err := db.DB(); err == nil {
		if err := sqlDB.Close(); err != nil {
			log.Printf("Failed to close database: %v", err)
		}
	}
}
