//go:build !windows

package main

import (
	"os"
	"testing"
)

// signalSelfForShutdown sends SIGINT to this process to trigger graceful shutdown.
// Unix only: Windows does not support delivering an os.Interrupt signal to a process.
func signalSelfForShutdown(t *testing.T) {
	t.Helper()
	proc, err := os.FindProcess(os.Getpid())
	if err != nil {
		t.Fatal(err)
	}
	if err := proc.Signal(os.Interrupt); err != nil {
		t.Fatal(err)
	}
}
