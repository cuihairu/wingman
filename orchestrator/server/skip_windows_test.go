//go:build windows

package main

import "testing"

// skipOnWindows skips the current test on Windows.
// Used by the SIGINT graceful shutdown tests: must be called at function entry,
// otherwise leaked server goroutines make TempDir cleanup fail (file in use).
func skipOnWindows(t *testing.T) {
	t.Helper()
	t.Skip("process interrupt signal is not supported on Windows")
}
