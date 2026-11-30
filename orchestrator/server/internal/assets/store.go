// Package assets provides template image asset storage on the Go server side.
//
// Assets (template images and other script companion files) uploaded via the Dashboard/HTTP API
// are stored at <AssetsDir>/<name>, with metadata (sha256/size/time) in a
// <AssetsDir>/.meta/<name>.json sidecar; delivery goes over the agent channel via the asset.sync
// command (handlers.AssetHandler, Dispatcher Reuse, see docs/architecture-decisions.md
// "Agent Groups & Batch Operations").
//
// The size limit matches internal/scripts.MaxInlineScriptSize (1MB): the frame protocol limit
// is 16MB, leaving ample headroom after inline base64; oversized assets should be distributed
// via URL fetch (A4 evolution, currently disabled).
package assets

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"sync"
	"time"
)

// MaxAssetSize maximum content size of a single asset (bytes).
const MaxAssetSize = 1 << 20

var (
	// ErrAssetTooLarge asset content exceeds MaxAssetSize.
	ErrAssetTooLarge = errors.New("asset too large")
	// ErrAssetNotFound asset does not exist.
	ErrAssetNotFound = errors.New("asset not found")
	// ErrInvalidName invalid asset name (empty/path traversal/control characters, etc.).
	ErrInvalidName = errors.New("invalid asset name")
)

// namePattern asset name allowlist: alphanumerics and . _ - (no path separators, to prevent traversal).
var namePattern = regexp.MustCompile(`^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$`)

// SanitizeName validates and returns an asset name (used for both upload and delivery payload
// validation, with identical rules on both ends). Invalid names return ErrInvalidName.
func SanitizeName(name string) (string, error) {
	if !namePattern.MatchString(name) || strings.Contains(name, "..") {
		return "", fmt.Errorf("%w: %q", ErrInvalidName, name)
	}
	return name, nil
}

// Meta asset metadata (shared by the sidecar JSON and API responses).
type Meta struct {
	Name       string    `json:"name"`
	Size       int64     `json:"size"`
	Sha256     string    `json:"sha256"`
	UploadedAt time.Time `json:"uploadedAt"`
}

// Store asset storage (metadata sidecars + content files in a directory, no DB dependency).
// Concurrency-safe (Save/List/Get/Delete are mutually exclusive).
type Store struct {
	mu  sync.Mutex
	dir string
}

// NewStore initializes asset storage under dir (directories are created lazily, on Save).
func NewStore(dir string) *Store {
	return &Store{dir: dir}
}

// Dir returns the storage root directory.
func (s *Store) Dir() string { return s.dir }

func (s *Store) metaDir() string { return filepath.Join(s.dir, ".meta") }

func (s *Store) contentPath(name string) string {
	return filepath.Join(s.dir, name)
}

func (s *Store) metaPath(name string) string {
	return filepath.Join(s.metaDir(), name+".json")
}

// Save writes asset content (atomically: temp file + rename), computes sha256 and persists the
// metadata sidecar. Same-name saves overwrite (sha256 changes with content, i.e. an implicit version).
func (s *Store) Save(name string, content []byte) (Meta, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if _, err := SanitizeName(name); err != nil {
		return Meta{}, err
	}
	if len(content) > MaxAssetSize {
		return Meta{}, fmt.Errorf("%w: %d bytes (max %d)", ErrAssetTooLarge, len(content), MaxAssetSize)
	}
	if err := os.MkdirAll(s.dir, 0o755); err != nil {
		return Meta{}, err
	}
	if err := os.MkdirAll(s.metaDir(), 0o755); err != nil {
		return Meta{}, err
	}

	sum := sha256.Sum256(content)
	meta := Meta{
		Name:       name,
		Size:       int64(len(content)),
		Sha256:     hex.EncodeToString(sum[:]),
		UploadedAt: time.Now().UTC(),
	}

	tmp, err := os.CreateTemp(s.dir, ".upload-*")
	if err != nil {
		return Meta{}, err
	}
	tmpPath := tmp.Name()
	if _, err := tmp.Write(content); err != nil {
		tmp.Close()
		os.Remove(tmpPath)
		return Meta{}, err
	}
	if err := tmp.Close(); err != nil {
		os.Remove(tmpPath)
		return Meta{}, err
	}
	if err := os.Rename(tmpPath, s.contentPath(name)); err != nil {
		os.Remove(tmpPath)
		return Meta{}, err
	}

	metaBytes, err := json.Marshal(meta)
	if err != nil {
		return meta, err
	}
	if err := os.WriteFile(s.metaPath(name), metaBytes, 0o644); err != nil {
		return meta, err
	}
	return meta, nil
}

// List returns metadata for all assets (sorted by name; entries with missing/corrupt sidecars are skipped).
func (s *Store) List() ([]Meta, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	entries, err := os.ReadDir(s.metaDir())
	if os.IsNotExist(err) {
		return []Meta{}, nil
	}
	if err != nil {
		return nil, err
	}
	out := []Meta{}
	for _, entry := range entries {
		if entry.IsDir() || !strings.HasSuffix(entry.Name(), ".json") {
			continue
		}
		raw, err := os.ReadFile(filepath.Join(s.metaDir(), entry.Name()))
		if err != nil {
			continue
		}
		var meta Meta
		if json.Unmarshal(raw, &meta) != nil || meta.Name == "" {
			continue
		}
		out = append(out, meta)
	}
	return out, nil
}

// Get returns asset content and metadata; returns ErrAssetNotFound if absent.
func (s *Store) Get(name string) ([]byte, Meta, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if _, err := SanitizeName(name); err != nil {
		return nil, Meta{}, err
	}
	meta, err := s.readMeta(name)
	if err != nil {
		return nil, Meta{}, err
	}
	content, err := os.ReadFile(s.contentPath(name))
	if os.IsNotExist(err) {
		return nil, Meta{}, ErrAssetNotFound
	}
	if err != nil {
		return nil, Meta{}, err
	}
	return content, meta, nil
}

// Delete removes asset content and the metadata sidecar; returns ErrAssetNotFound if absent.
func (s *Store) Delete(name string) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	if _, err := SanitizeName(name); err != nil {
		return err
	}
	if _, err := s.readMeta(name); err != nil {
		return err
	}
	if err := os.Remove(s.contentPath(name)); err != nil && !os.IsNotExist(err) {
		return err
	}
	if err := os.Remove(s.metaPath(name)); err != nil && !os.IsNotExist(err) {
		return err
	}
	return nil
}

func (s *Store) readMeta(name string) (Meta, error) {
	raw, err := os.ReadFile(s.metaPath(name))
	if os.IsNotExist(err) {
		return Meta{}, ErrAssetNotFound
	}
	if err != nil {
		return Meta{}, err
	}
	var meta Meta
	if json.Unmarshal(raw, &meta) != nil {
		return Meta{}, ErrAssetNotFound
	}
	return meta, nil
}
