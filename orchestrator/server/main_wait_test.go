package main

import (
	"bytes"
	"context"
	"errors"
	"fmt"
	"net"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	ws "github.com/cuihaitao/wingman/orchestrator/server/pkg/websocket"
	"gorm.io/driver/sqlite"
	"gorm.io/gorm"
)

// envMainChild marks the test binary to be re-executed as a main() child process (see TestMain).
const envMainChild = "WINGMAN_TEST_MAIN_CHILD"

// TestMain supports a child-process mode: with envMainChild=1 set, it runs main() itself,
// used to cover main()'s log.Fatalf branch (main cannot be tested in-process —
// Fatalf would terminate the test process). Normal mode runs the test suite as usual.
func TestMain(m *testing.M) {
	if os.Getenv(envMainChild) == "1" {
		main()
		return
	}
	os.Exit(m.Run())
}

// findGoCoverDir extracts the coverage output directory given by -test.gocoverdir= from
// this test process's args (present only under go test -cover). The child process writes
// to the same directory so coverage can be merged.
func findGoCoverDir() string {
	for _, arg := range os.Args {
		if strings.HasPrefix(arg, "-test.gocoverdir=") {
			return strings.TrimPrefix(arg, "-test.gocoverdir=")
		}
	}
	return ""
}

// TestMainFatalsOnRunError re-executes the test binary to run main() directly:
// an invalid JWT secret makes run() return a config error quickly, and main() should
// log.Fatalf with exit code 1 and an error prefix on stderr (covers main()'s Fatalf branch).
func TestMainFatalsOnRunError(t *testing.T) {
	exe, err := os.Executable()
	if err != nil {
		t.Fatalf("resolve test binary: %v", err)
	}

	gocoverdir := findGoCoverDir()
	if gocoverdir == "" {
		gocoverdir = t.TempDir() // safe even without -cover (hooks need a non-empty dir)
	}

	cmd := exec.Command(exe)
	cmd.Env = append(os.Environ(),
		envMainChild+"=1",
		"WINGMAN_JWT_SECRET=short", // < 32 chars → run() returns invalid configuration
		"GOCOVERDIR="+gocoverdir,
	)
	var stderr bytes.Buffer
	cmd.Stderr = &stderr

	err = cmd.Run()
	if err == nil {
		t.Fatalf("main should exit non-zero on run error, stderr: %s", stderr.String())
	}
	var exitErr *exec.ExitError
	if !errors.As(err, &exitErr) {
		t.Fatalf("expected ExitError, got %v", err)
	}
	if code := exitErr.ExitCode(); code != 1 {
		t.Errorf("expected exit code 1, got %d", code)
	}
	if !strings.Contains(stderr.String(), "server exited with error") {
		t.Errorf("stderr should contain fatal message, got: %s", stderr.String())
	}
}

// ---------- waitHTTPServer branches ----------

// waitTestComponents builds the real components waitHTTPServer needs (listener/registry/db).
func waitTestComponents(t *testing.T) (*agent.FrameListener, *agent.Registry, *gorm.DB) {
	t.Helper()
	hub := ws.NewHub()
	go hub.Run()
	registry := agent.NewRegistry(hub)
	listener := agent.NewFrameListener(registry, hub)
	dsn := fmt.Sprintf("file:wait_cov_%d?mode=memory&cache=shared", time.Now().UnixNano())
	db, err := gorm.Open(sqlite.Open(dsn), &gorm.Config{})
	if err != nil {
		t.Fatal(err)
	}
	return listener, registry, db
}

// HTTP startup failure (errCh returns an error): should be wrapped as "failed to start
// server" with components cleaned up.
func TestWaitHTTPServerStartError(t *testing.T) {
	listener, registry, db := waitTestComponents(t)

	errCh := make(chan error, 1)
	errCh <- errors.New("listen tcp 127.0.0.1:1: bind: address already in use")

	err := waitHTTPServer(context.Background(), &http.Server{}, errCh, listener, registry, db)
	if err == nil || !strings.Contains(err.Error(), "failed to start server") {
		t.Fatalf("expected start failure error, got %v", err)
	}
}

// errCh returns nil (matching the semantics of run() normalizing srv's ErrServerClosed):
// waitHTTPServer should return nil.
func TestWaitHTTPServerReturnsNilAfterServerClosed(t *testing.T) {
	listener, registry, db := waitTestComponents(t)

	errCh := make(chan error, 1)
	errCh <- nil

	if err := waitHTTPServer(context.Background(), &http.Server{}, errCh, listener, registry, db); err != nil {
		t.Fatalf("expected nil, got %v", err)
	}
}

// blockingListener's Accept blocks before the first connection; Close unblocks it and
// forcibly returns an error: srv.Shutdown closes the listener first, then waits for all
// Accept loops to exit (listenerGroup.Wait), so Close must make Accept return or Shutdown
// deadlocks. Close's error is collected and returned by Shutdown, covering waitHTTPServer's
// error log branch (the error is only logged and does not affect the final nil return).
type blockingListener struct {
	accepted   chan struct{} // closed on the first Accept call
	closed     chan struct{} // closed by Close, unblocking Accept
	acceptOnce sync.Once
	closeOnce  sync.Once
}

func (b *blockingListener) Accept() (net.Conn, error) {
	b.acceptOnce.Do(func() { close(b.accepted) })
	<-b.closed
	return nil, errors.New("listener closed")
}

func (b *blockingListener) Close() error {
	b.closeOnce.Do(func() { close(b.closed) })
	return errors.New("forced close failure")
}

func (b *blockingListener) Addr() net.Addr { return &net.TCPAddr{} }

func TestWaitHTTPServerShutdownError(t *testing.T) {
	listener, registry, db := waitTestComponents(t)

	bl := &blockingListener{accepted: make(chan struct{}), closed: make(chan struct{})}
	srv := &http.Server{Handler: http.NewServeMux()}
	go func() { _ = srv.Serve(bl) }()
	<-bl.accepted // Serve has registered the listener, so Shutdown will close it

	ctx, cancel := context.WithCancel(context.Background())
	errCh := make(chan error, 1) // never written: ensures the select only takes the ctx.Done branch

	done := make(chan error, 1)
	go func() { done <- waitHTTPServer(ctx, srv, errCh, listener, registry, db) }()
	time.Sleep(100 * time.Millisecond) // let waitHTTPServer block on the select
	cancel()

	select {
	case err := <-done:
		if err != nil {
			t.Fatalf("shutdown errors are only logged; expected nil, got %v", err)
		}
	case <-time.After(10 * time.Second):
		t.Fatal("waitHTTPServer did not return after cancel")
	}
}

// ---------- seedRBAC failure does not block startup ----------

// Seed failure is only logged: in the port-occupied scenario run() should still reach the
// HTTP bind and return "failed to start server" (proving the seed failure did not interrupt
// assembly; covers its log branch).
func TestRunContinuesWhenRBACSeedFails(t *testing.T) {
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

	probe, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	agentPort := probe.Addr().(*net.TCPAddr).Port
	probe.Close()

	oldSeed := seedRBAC
	seedRBAC = func(db *gorm.DB) error { return errors.New("forced seed failure") }
	t.Cleanup(func() { seedRBAC = oldSeed })

	t.Setenv("WINGMAN_JWT_SECRET", "0123456789abcdef0123456789abcdef")
	t.Setenv("WINGMAN_HOST", "127.0.0.1")
	t.Setenv("WINGMAN_PORT", strconv.Itoa(blockedPort))
	t.Setenv("WINGMAN_DB_PATH", filepath.Join(tmp, "seedfail.db"))
	t.Setenv("WINGMAN_STATIC_DIR", filepath.Join(tmp, "static"))
	t.Setenv("WINGMAN_AGENT_ADDR", "127.0.0.1:"+strconv.Itoa(agentPort))
	t.Setenv("WINGMAN_SCRIPTS_DIR", filepath.Join(tmp, "scripts"))
	t.Setenv("WINGMAN_ADMIN_PASSWORD", "Str0ng!pw")

	done := make(chan error, 1)
	go func() { done <- run() }()
	select {
	case err := <-done:
		if err == nil || !strings.Contains(err.Error(), "failed to start server") {
			t.Fatalf("seed failure should not abort startup; expected http bind error, got %v", err)
		}
	case <-time.After(30 * time.Second):
		t.Fatal("run did not return")
	}
}
