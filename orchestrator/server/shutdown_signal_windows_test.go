//go:build windows

package main

import "testing"

// signalSelfForShutdown skips on Windows: os.Process.Signal(os.Interrupt) is not
// supported there (no process signal mechanism); the SIGINT graceful shutdown path is
// verified on Unix only.
func signalSelfForShutdown(t *testing.T) {
	t.Helper()
	t.Skip("process interrupt signal is not supported on Windows")
}
