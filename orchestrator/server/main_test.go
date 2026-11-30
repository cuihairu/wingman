package main

import (
	"net"
	"os"
	"path/filepath"
	"strconv"
	"strings"

	"testing"
	"time"
)

// run() goes through the full assembly flow: occupy the target HTTP port so r.Run's bind
// fails and returns an error, letting the test cover the whole assembly logic — config
// loading, database migration, RBAC seeding, route registration, and so on.
func TestRunFullAssemblyPortConflict(t *testing.T) {
	// Isolate the working directory to avoid creating ./data and scripts inside the repo
	tmp := t.TempDir()
	oldWD, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	if err := os.Chdir(tmp); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { os.Chdir(oldWD) })

	// Occupy a port to force r.Run to fail
	blocker, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer blocker.Close()
	blockedPort := blocker.Addr().(*net.TCPAddr).Port

	// Pick a random TCP port for the agent listener to avoid conflicts with other tests
	probe, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	agentPort := probe.Addr().(*net.TCPAddr).Port
	probe.Close()

	t.Setenv("WINGMAN_JWT_SECRET", "0123456789abcdef0123456789abcdef")
	t.Setenv("WINGMAN_HOST", "127.0.0.1")
	t.Setenv("WINGMAN_PORT", strconv.Itoa(blockedPort))
	t.Setenv("WINGMAN_DB_PATH", filepath.Join(tmp, "test-wingman.db"))
	t.Setenv("WINGMAN_STATIC_DIR", filepath.Join(tmp, "static"))
	t.Setenv("WINGMAN_AGENT_ADDR", "127.0.0.1:"+strconv.Itoa(agentPort))
	t.Setenv("WINGMAN_SCRIPTS_DIR", filepath.Join(tmp, "scripts"))
	t.Setenv("WINGMAN_ADMIN_PASSWORD", "Str0ng!pw")

	done := make(chan error, 1)
	go func() { done <- run() }()

	select {
	case err := <-done:
		if err == nil {
			t.Fatal("run should fail when the HTTP port is occupied")
		}
		if !strings.Contains(err.Error(), "failed to start server") {
			t.Errorf("unexpected error: %v", err)
		}
	case <-time.After(30 * time.Second):
		t.Fatal("run did not return on port conflict")
	}

	// The data directory should have been created
	if _, err := os.Stat(filepath.Join(tmp, "data")); err != nil {
		t.Errorf("data directory should be created: %v", err)
	}
}

// Invalid config should fail fast (no later assembly steps triggered).
func TestRunInvalidConfig(t *testing.T) {
	tmp := t.TempDir()
	oldWD, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	if err := os.Chdir(tmp); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { os.Chdir(oldWD) })

	t.Setenv("WINGMAN_JWT_SECRET", "short") // < 32 chars → config error
	t.Setenv("WINGMAN_DB_PATH", filepath.Join(tmp, "x.db"))

	done := make(chan error, 1)
	go func() { done <- run() }()
	select {
	case err := <-done:
		if err == nil || !strings.Contains(err.Error(), "invalid configuration") {
			t.Errorf("expected config error, got %v", err)
		}
	case <-time.After(10 * time.Second):
		t.Fatal("run did not return on invalid config")
	}
}

// After a full startup, send SIGINT: run() should gracefully shut down the HTTP server,
// agent listener, and database, then return nil.
// signal.NotifyContext intercepts SIGINT, so the test process itself is not terminated.
func TestRunGracefulShutdownOnSIGINT(t *testing.T) {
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

	t.Setenv("WINGMAN_JWT_SECRET", "0123456789abcdef0123456789abcdef")
	t.Setenv("WINGMAN_HOST", "127.0.0.1")
	t.Setenv("WINGMAN_PORT", strconv.Itoa(httpPort))
	t.Setenv("WINGMAN_DB_PATH", filepath.Join(tmp, "graceful.db"))
	t.Setenv("WINGMAN_STATIC_DIR", filepath.Join(tmp, "static"))
	t.Setenv("WINGMAN_AGENT_ADDR", "127.0.0.1:"+strconv.Itoa(agentPort))
	t.Setenv("WINGMAN_SCRIPTS_DIR", filepath.Join(tmp, "scripts"))
	t.Setenv("WINGMAN_ADMIN_PASSWORD", "Str0ng!pw")

	done := make(chan error, 1)
	go func() { done <- run() }()

	// Wait for the HTTP server to become ready: an independent 60s window plus fail-fast
	// Fatalf at expiry (waitTCPUp, see main_coverage_test.go). The hand-rolled 15s polling
	// was a fourth instance of the same defect family fixed in d22abe3 that that fix missed:
	// with -race plus high load on the shared machine, server startup was measured above 30s,
	// so a 15s window only misjudges the readiness wait as a failure at load peaks.
	waitTCPUp(t, "http server", "127.0.0.1:"+strconv.Itoa(httpPort), 60*time.Second).Close()

	// Send SIGINT to trigger graceful shutdown (Windows has no process signal mechanism;
	// the whole test is skipped there)
	signalSelfForShutdown(t)

	select {
	case err := <-done:
		if err != nil {
			t.Fatalf("graceful shutdown should return nil, got: %v", err)
		}
	case <-time.After(30 * time.Second):
		t.Fatal("run did not return after SIGINT")
	}

	// After shutdown the port should no longer accept connections
	conn, err := net.DialTimeout("tcp", "127.0.0.1:"+strconv.Itoa(httpPort), 200*time.Millisecond)
	if err == nil {
		conn.Close()
		t.Error("HTTP port should be closed after shutdown")
	}
}
