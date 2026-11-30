//go:build !windows

package main

import "testing"

// skipOnWindows is a no-op on non-Windows platforms.
func skipOnWindows(_ *testing.T) {}
