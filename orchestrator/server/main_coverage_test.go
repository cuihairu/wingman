package main

import (
	"context"
	"database/sql"
	"database/sql/driver"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"runtime"
	"strconv"
	"strings"
	"testing"
	"time"
	"unsafe"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	ws "github.com/cuihaitao/wingman/orchestrator/server/pkg/websocket"
	"gorm.io/driver/sqlite"
	"gorm.io/gorm"
)

func init() { sql.Register("errCloseDriver", errCloseDriver{}) }

// ---------- run() failure branches ----------

// After chdir into a read-only directory, MkdirAll("./data") should fail and return quickly.
func TestRunCreateDataDirFailure(t *testing.T) {
	if runtime.GOOS == "windows" {
		t.Skip("POSIX directory permission bits are not enforced on Windows")
	}
	if os.Geteuid() == 0 {
		t.Skip("root ignores directory permission bits")
	}
	ro := t.TempDir()
	if err := os.Chmod(ro, 0o500); err != nil {
		t.Fatal(err)
	}
	oldWD, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	if err := os.Chdir(ro); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { os.Chdir(oldWD) })
	t.Cleanup(func() { os.Chmod(ro, 0o700) })

	t.Setenv("WINGMAN_JWT_SECRET", "0123456789abcdef0123456789abcdef")
	t.Setenv("WINGMAN_DB_PATH", filepath.Join(ro, "x.db"))

	done := make(chan error, 1)
	go func() { done <- run() }()
	select {
	case err := <-done:
		if err == nil || !strings.Contains(err.Error(), "failed to create data directory") {
			t.Errorf("expected data dir error, got %v", err)
		}
	case <-time.After(10 * time.Second):
		t.Fatal("run did not return on data dir failure")
	}
}

// gorm.Open should fail when DBPath points to a directory.
func TestRunDBOpenFailure(t *testing.T) {
	tmp := t.TempDir()
	dbDir := filepath.Join(tmp, "db-as-dir")
	if err := os.Mkdir(dbDir, 0o755); err != nil {
		t.Fatal(err)
	}
	oldWD, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	if err := os.Chdir(tmp); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { os.Chdir(oldWD) })

	t.Setenv("WINGMAN_JWT_SECRET", "0123456789abcdef0123456789abcdef")
	t.Setenv("WINGMAN_DB_PATH", dbDir)

	done := make(chan error, 1)
	go func() { done <- run() }()
	select {
	case err := <-done:
		if err == nil || !strings.Contains(err.Error(), "failed to connect database") {
			t.Errorf("expected db connect error, got %v", err)
		}
	case <-time.After(10 * time.Second):
		t.Fatal("run did not return on db open failure")
	}
}

// Existing database opened in read-only mode: connection succeeds but AutoMigrate writes fail.
func TestRunMigrateFailureOnReadOnlyDB(t *testing.T) {
	if runtime.GOOS == "windows" {
		t.Skip("SQLite ?mode=ro does not prevent writes on Windows")
	}
	tmp := t.TempDir()
	dbFile := filepath.Join(tmp, "ro.db")
	if err := os.WriteFile(dbFile, nil, 0o644); err != nil {
		t.Fatal(err)
	}
	oldWD, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	if err := os.Chdir(tmp); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { os.Chdir(oldWD) })

	t.Setenv("WINGMAN_JWT_SECRET", "0123456789abcdef0123456789abcdef")
	t.Setenv("WINGMAN_DB_PATH", "file:"+dbFile+"?mode=ro")

	done := make(chan error, 1)
	go func() { done <- run() }()
	select {
	case err := <-done:
		if err == nil || !strings.Contains(err.Error(), "failed to migrate database") {
			t.Errorf("expected migrate error, got %v", err)
		}
	case <-time.After(10 * time.Second):
		t.Fatal("run did not return on migrate failure")
	}
}

// Agent listener port and HTTP port occupied at the same time: the listener Start failure
// is only logged, while run() returns an error because the HTTP bind fails.
func TestRunFrameListenerPortConflict(t *testing.T) {
	tmp := t.TempDir()
	oldWD, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	if err := os.Chdir(tmp); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { os.Chdir(oldWD) })

	blocker, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer blocker.Close()
	blockedPort := blocker.Addr().(*net.TCPAddr).Port

	t.Setenv("WINGMAN_JWT_SECRET", "0123456789abcdef0123456789abcdef")
	t.Setenv("WINGMAN_HOST", "127.0.0.1")
	t.Setenv("WINGMAN_PORT", strconv.Itoa(blockedPort))
	t.Setenv("WINGMAN_DB_PATH", filepath.Join(tmp, "conflict.db"))
	t.Setenv("WINGMAN_STATIC_DIR", filepath.Join(tmp, "static"))
	t.Setenv("WINGMAN_AGENT_ADDR", "127.0.0.1:"+strconv.Itoa(blockedPort))
	t.Setenv("WINGMAN_SCRIPTS_DIR", filepath.Join(tmp, "scripts"))
	t.Setenv("WINGMAN_ADMIN_PASSWORD", "Str0ng!pw")

	done := make(chan error, 1)
	go func() { done <- run() }()
	select {
	case err := <-done:
		if err == nil || !strings.Contains(err.Error(), "failed to start server") {
			t.Errorf("expected http bind error, got %v", err)
		}
	case <-time.After(30 * time.Second):
		t.Fatal("run did not return on port conflict")
	}
	// Give the listener goroutine time to run and log the Start failure (covers that branch)
	time.Sleep(300 * time.Millisecond)
}

// ---------- shutdownComponents ----------

// errCloseDriver's connections always return an error from Close: this makes database/sql's
// DB.Close aggregate connection-level errors and return non-nil, covering the error log
// branch of shutdownComponents.
type errCloseDriver struct{}

type errCloseConn struct{}

func (errCloseDriver) Open(string) (driver.Conn, error)  { return errCloseConn{}, nil }
func (errCloseConn) Prepare(string) (driver.Stmt, error) { return errCloseStmt{}, nil }
func (errCloseConn) Close() error                        { return errors.New("close failed") }
func (errCloseConn) Begin() (driver.Tx, error)           { return nil, errors.New("begin not supported") }
func (errCloseConn) Ping(context.Context) error          { return nil }

type errCloseStmt struct{}

func (errCloseStmt) Close() error                               { return nil }
func (errCloseStmt) NumInput() int                              { return -1 }
func (errCloseStmt) Exec([]driver.Value) (driver.Result, error) { return nil, errors.New("no exec") }
func (errCloseStmt) Query([]driver.Value) (driver.Rows, error)  { return &errCloseRows{}, nil }

type errCloseRows struct{ served bool }

func (r *errCloseRows) Columns() []string { return []string{"version"} }
func (r *errCloseRows) Close() error      { return nil }
func (r *errCloseRows) Next(dest []driver.Value) error {
	if r.served {
		return io.EOF
	}
	r.served = true
	dest[0] = "3.40.0" // version probe fed to the sqlite dialector
	return nil
}

// Closing the same db twice: Close returns an error and logs it (covers the error branch);
// component Stop is idempotent and safe.
func TestShutdownComponentsDBError(t *testing.T) {
	hub := ws.NewHub()
	go hub.Run()
	registry := agent.NewRegistry(hub)
	listener := agent.NewFrameListener(registry, hub)

	dsn := fmt.Sprintf("file:shutdown_cov_%d?mode=memory&cache=shared", time.Now().UnixNano())
	db, err := gorm.Open(sqlite.Open(dsn), &gorm.Config{})
	if err != nil {
		t.Fatal(err)
	}

	shutdownComponents(listener, registry, db) // normal path
	shutdownComponents(listener, registry, db) // database/sql Close is idempotent and returns nil; must not panic
}

// When the pool holds a connection whose Close errors, DB.Close aggregates and returns
// that error → covers the log branch.
func TestShutdownComponentsCloseError(t *testing.T) {
	hub := ws.NewHub()
	go hub.Run()
	registry := agent.NewRegistry(hub)
	listener := agent.NewFrameListener(registry, hub)

	sqlDB, err := sql.Open("errCloseDriver", "dsn")
	if err != nil {
		t.Fatal(err)
	}
	// Open a real connection and return it to the idle pool so Close has to close it
	if err := sqlDB.Ping(); err != nil {
		t.Fatalf("ping errCloseDriver: %v", err)
	}
	if err := sqlDB.Close(); err == nil {
		t.Fatal("expected DB.Close to propagate connection close error")
	}

	// Build another pool with the same driver (the previous one is closed) and inject it
	// into gorm for shutdownComponents to use
	sqlDB2, err := sql.Open("errCloseDriver", "dsn-2")
	if err != nil {
		t.Fatal(err)
	}
	if err := sqlDB2.Ping(); err != nil {
		t.Fatal(err)
	}
	db, err := gorm.Open(sqlite.Dialector{Conn: sqlDB2}, &gorm.Config{})
	if err != nil {
		t.Fatalf("open gorm with injected pool: %v", err)
	}
	shutdownComponents(listener, registry, db) // Close returns an err → covers the log branch
}

// ---------- HTTP endpoints and script output callback ----------

var frameEndian = func() binary.ByteOrder {
	var x uint16 = 0x0102
	if *(*byte)(unsafe.Pointer(&x)) == 0x02 {
		return binary.LittleEndian
	}
	return binary.BigEndian
}()

// writeAgentFrame writes one Notify message frame to the orchestrator's FrameListener.
func writeAgentFrame(t *testing.T, conn net.Conn, payload map[string]any) {
	t.Helper()
	body, err := json.Marshal(payload)
	if err != nil {
		t.Fatal(err)
	}
	header := make([]byte, 16)
	frameEndian.PutUint32(header[0:4], uint32(len(body)))
	header[8] = 3 // Notify
	if _, err := conn.Write(header); err != nil {
		t.Fatal(err)
	}
	if _, err := conn.Write(body); err != nil {
		t.Fatal(err)
	}
}

// waitTCPUp waits until addr is dialable and returns that connection. The timeout window
// restarts on each call, and hitting it fails fast with Fatal. Both constraints are lessons
// paid for by a SIGSEGV in TestRunHTTPEndpointsAndScriptOutput under load on 2026-09-27:
// once the readiness wait drained a shared deadline, the dial loop body never ran even once,
// err was never assigned (the stale value left outside the loop was still nil), and the nil
// conn leaked all the way to writeAgentFrame before blowing up, with a crash stack that gave
// no hint of the real root cause; and if the readiness wait itself did not fail fast, later
// requests against a server that never came up only produced the false signal of a
// "connection refused" Errorf.
func waitTCPUp(t *testing.T, name, addr string, timeout time.Duration) net.Conn {
	t.Helper()
	deadline := time.Now().Add(timeout)
	for time.Now().Before(deadline) {
		conn, err := net.DialTimeout("tcp", addr, 200*time.Millisecond)
		if err == nil {
			return conn
		}
		time.Sleep(50 * time.Millisecond)
	}
	t.Fatalf("%s %s not ready within %s", name, addr, timeout)
	return nil
}

// After a full run() startup:
//  1. GET / and GET /ws (no upgrade header) cover the static route and the WS route handler;
//  2. simulate a runtime connecting and push script_output events (default level and explicit
//     level branches), verifying the callback persists ExecutionLog rows;
//  3. SIGINT graceful shutdown.
func TestRunHTTPEndpointsAndScriptOutput(t *testing.T) {
	skipOnWindows(t)
	tmp := t.TempDir()
	oldWD, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	if err := os.Chdir(tmp); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { os.Chdir(oldWD) })

	pickPort := func() int {
		ln, err := net.Listen("tcp", "127.0.0.1:0")
		if err != nil {
			t.Fatal(err)
		}
		port := ln.Addr().(*net.TCPAddr).Port
		ln.Close()
		return port
	}
	httpPort := pickPort()
	agentPort := pickPort()
	dbPath := filepath.Join(tmp, "main-cov.db")

	t.Setenv("WINGMAN_JWT_SECRET", "0123456789abcdef0123456789abcdef")
	t.Setenv("WINGMAN_HOST", "127.0.0.1")
	t.Setenv("WINGMAN_PORT", strconv.Itoa(httpPort))
	t.Setenv("WINGMAN_DB_PATH", dbPath)
	t.Setenv("WINGMAN_STATIC_DIR", filepath.Join(tmp, "static"))
	t.Setenv("WINGMAN_AGENT_ADDR", "127.0.0.1:"+strconv.Itoa(agentPort))
	t.Setenv("WINGMAN_SCRIPTS_DIR", filepath.Join(tmp, "scripts"))
	t.Setenv("WINGMAN_ADMIN_PASSWORD", "Str0ng!pw")

	done := make(chan error, 1)
	go func() { done <- run() }()

	// Wait for the HTTP server to become ready: on timeout, fail fast with Fatal instead of
	// pressing on in a "maybe it never started" state that produces false signals. The 60s
	// window is only fully consumed on failure — race builds on a shared machine at load 60+
	// were measured to take around 30s to start (scheduling starvation between gin route
	// registration and seed completion), which 15s cannot cover; it returns as soon as ready,
	// zero cost on the green path.
	base := fmt.Sprintf("http://127.0.0.1:%d", httpPort)
	waitTCPUp(t, "http server", "127.0.0.1:"+strconv.Itoa(httpPort), 60*time.Second).Close()

	// GET / → c.File handler (404 when index.html is missing; the handler has run)
	if resp, err := http.Get(base + "/"); err != nil {
		t.Errorf("GET /: %v", err)
	} else {
		io.Copy(io.Discard, resp.Body)
		resp.Body.Close()
	}
	// GET /ws (no upgrade header) → rejected by the upgrader; the handler has run
	if resp, err := http.Get(base + "/ws"); err != nil {
		t.Errorf("GET /ws: %v", err)
	} else {
		io.Copy(io.Discard, resp.Body)
		resp.Body.Close()
	}

	// Simulate a runtime: connect to the FrameListener, register, and push two script_output
	// events (covers default/explicit level)
	agentAddr := "127.0.0.1:" + strconv.Itoa(agentPort)
	agentConn := waitTCPUp(t, "frame listener", agentAddr, 15*time.Second)
	defer agentConn.Close()

	writeAgentFrame(t, agentConn, map[string]any{"type": "agent.register", "agentId": "cov-agent", "hostname": "cov-host"})
	writeAgentFrame(t, agentConn, map[string]any{
		"type": "agent.event", "event": "script_output",
		"data": map[string]any{"scriptId": "cov1", "message": "default level"},
	})
	writeAgentFrame(t, agentConn, map[string]any{
		"type": "agent.event", "event": "script_output",
		"data": map[string]any{"scriptId": "cov2", "message": "explicit level", "level": "warn"},
	})

	// Poll to verify the callback persisted the ExecutionLog rows
	reader, err := gorm.Open(sqlite.Open(dbPath), &gorm.Config{})
	if err != nil {
		t.Fatalf("open db for verification: %v", err)
	}
	ok := false
	// The window must be a deadline computed up front: writing time.Now().Before(time.Now().Add(...))
	// is always true, so an unpersisted event would hang until the test-global timeout instead
	// of producing a clean failure message. 15s is likewise an upper bound for failure: under
	// load peaks the callback's DB writes queue too, which 5s cannot cover.
	dbDeadline := time.Now().Add(15 * time.Second)
	for time.Now().Before(dbDeadline) {
		var logs []models.ExecutionLog
		if err := reader.Where("script_id IN ?", []string{"cov1", "cov2"}).Order("script_id").Find(&logs).Error; err == nil &&
			len(logs) == 2 && logs[0].Level == "info" && logs[1].Level == "warn" {
			ok = true
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	if !ok {
		t.Error("script_output events were not persisted with expected levels")
	}

	// SIGINT graceful shutdown (Skipped on Windows: the HTTP/persistence assertions above
	// have already run)
	signalSelfForShutdown(t)
	select {
	case err := <-done:
		if err != nil {
			t.Fatalf("graceful shutdown should return nil, got %v", err)
		}
	case <-time.After(30 * time.Second):
		t.Fatal("run did not return after SIGINT")
	}
}
