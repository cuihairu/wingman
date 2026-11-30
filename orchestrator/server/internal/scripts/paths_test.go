package scripts

import (
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
)

func TestNewStoreCleansRoot(t *testing.T) {
	// Build inputs with the platform separator to avoid hardcoding Unix paths
	// (on Windows Clean would yield \tmp\scripts)
	rel := NewStore(filepath.Join("scripts", "root") + string(filepath.Separator))
	if rel.Root() != filepath.Clean(filepath.Join("scripts", "root")) {
		t.Errorf("relative root not cleaned: got %q", rel.Root())
	}

	tmp := t.TempDir()
	if got := NewStore(tmp + string(filepath.Separator)).Root(); got != filepath.Clean(tmp) {
		t.Errorf("absolute root not cleaned: got %q want %q", got, filepath.Clean(tmp))
	}
}

func TestResolveValid(t *testing.T) {
	root := t.TempDir()
	s := NewStore(root)

	got, err := s.Resolve("hello.lua")
	if err != nil {
		t.Fatalf("resolve: %v", err)
	}
	want := filepath.Join(root, "hello.lua")
	if got != want {
		t.Errorf("got %q, want %q", got, want)
	}

	// Nested subdirectory paths are valid
	got, err = s.Resolve("sub/dir/run.lua")
	if err != nil {
		t.Fatalf("resolve nested: %v", err)
	}
	if got != filepath.Join(root, "sub", "dir", "run.lua") {
		t.Errorf("unexpected nested path: %q", got)
	}
}

func TestResolveRejectsInvalid(t *testing.T) {
	s := NewStore(t.TempDir())

	cases := []struct {
		name string
		in   string
	}{
		{"empty", ""},
		{"whitespace", "   "},
		// The absolute path must be built platform-specific: /etc/passwd.lua is not
		// absolute on Windows, so IsAbs misses it and Resolve would return validly.
		{"absolute", filepath.Join(os.TempDir(), "wingman-abs.lua")},
		{"escape parent", "../outside.lua"},
		{"nested escape", "sub/../../outside.lua"},
		{"non-lua ext", "readme.txt"},
		{"no ext", "readme"},
	}
	for _, tc := range cases {
		if _, err := s.Resolve(tc.in); err == nil {
			t.Errorf("%s: expected error for %q", tc.name, tc.in)
		}
	}
}

func TestResolvePropagatesRelError(t *testing.T) {
	s := NewStore(t.TempDir())
	orig := filepathRel
	defer func() { filepathRel = orig }()
	filepathRel = func(basepath, targpath string) (string, error) {
		return "", fmt.Errorf("injected rel failure")
	}
	if _, err := s.Resolve("x.lua"); err == nil || !strings.Contains(err.Error(), "injected rel failure") {
		t.Fatalf("expected injected rel error, got %v", err)
	}
}

func TestDisplayPath(t *testing.T) {
	root := t.TempDir()
	full := filepath.Join(root, "a", "b.lua")

	got := DisplayPath(root, full)
	if got != "a/b.lua" {
		t.Errorf("expected a/b.lua, got %q", got)
	}

	// Falls back to the original path when Rel fails (triggered when mixing relative/absolute)
	if got := DisplayPath("relative/root", "/abs/path.lua"); got != "/abs/path.lua" {
		t.Errorf("expected fallback to full path, got %q", got)
	}
	// Windows separators are normalized to /
	if runtime.GOOS == "windows" {
		if got := DisplayPath(`C:\r`, `C:\r\x.lua`); got != "x.lua" {
			t.Errorf("expected slash-normalized path, got %q", got)
		}
	}
}
