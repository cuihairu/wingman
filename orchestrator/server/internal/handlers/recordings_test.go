package handlers

// Session recording retrieval handler tests (design §16): 501 when unconfigured,
// list ordering and suffix filtering, name validation rejecting path traversal,
// download/delete happy paths and 404s, audit persistence.

import (
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// newRecordingsEnv builds the test routes (admin identity injected directly) and the recording directory.
func newRecordingsEnv(t *testing.T, configured bool) (*gin.Engine, string, *gorm.DB) {
	t.Helper()
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	dir := ""
	if configured {
		dir = t.TempDir()
	}
	rh := NewRecordingsHandler(db, dir)
	r := gin.New()
	grp := r.Group("/api/remote/recordings", asAdmin(1))
	{
		grp.GET("", rh.HandleList)
		grp.GET("/:name/download", rh.HandleDownload)
		grp.DELETE("/:name", rh.HandleDelete)
	}
	return r, dir, db
}

func writeRecording(t *testing.T, dir, name, content string) string {
	t.Helper()
	full := filepath.Join(dir, name)
	if err := os.WriteFile(full, []byte(content), 0o600); err != nil {
		t.Fatalf("write recording: %v", err)
	}
	return full
}

func TestRecordingsNotConfiguredReturns501(t *testing.T) {
	r, _, _ := newRecordingsEnv(t, false)
	for _, tc := range []struct{ method, path string }{
		{http.MethodGet, "/api/remote/recordings"},
		{http.MethodGet, "/api/remote/recordings/a.mjs/download"},
		{http.MethodDelete, "/api/remote/recordings/a.mjs"},
	} {
		w := httptest.NewRecorder()
		req := httptest.NewRequest(tc.method, tc.path, nil)
		r.ServeHTTP(w, req)
		if w.Code != http.StatusNotImplemented {
			t.Fatalf("%s %s: got %d want 501 (%s)", tc.method, tc.path, w.Code, w.Body.String())
		}
		if !strings.Contains(w.Body.String(), "recording not configured") {
			t.Errorf("%s %s: error should explain config: %s", tc.method, tc.path, w.Body.String())
		}
	}
}

func TestRecordingsListFiltersAndSorts(t *testing.T) {
	r, dir, _ := newRecordingsEnv(t, true)
	writeRecording(t, dir, "older.mjs", "aaa")
	time.Sleep(10 * time.Millisecond) // keep mtimes distinguishable
	writeRecording(t, dir, "newer.mjs", "bbbb")
	// Non-.mjs files and subdirectories are excluded from the list
	writeRecording(t, dir, "notes.txt", "x")
	if err := os.Mkdir(filepath.Join(dir, "sub"), 0o700); err != nil {
		t.Fatalf("mkdir: %v", err)
	}

	w := httptest.NewRecorder()
	req := httptest.NewRequest(http.MethodGet, "/api/remote/recordings", nil)
	r.ServeHTTP(w, req)
	if w.Code != http.StatusOK {
		t.Fatalf("list: got %d want 200 (%s)", w.Code, w.Body.String())
	}
	body := w.Body.String()
	if !strings.Contains(body, "newer.mjs") || !strings.Contains(body, "older.mjs") {
		t.Fatalf("list should contain both recordings: %s", body)
	}
	if strings.Contains(body, "notes.txt") {
		t.Errorf("non-mjs files must be filtered: %s", body)
	}
	// mtime descending: newer first
	if strings.Index(body, "newer.mjs") > strings.Index(body, "older.mjs") {
		t.Errorf("list must sort by mtime desc: %s", body)
	}
}

func TestRecordingsListEmptyDirMissingIsOK(t *testing.T) {
	// A missing directory (guacd has not created it yet) is a normal empty state when no recordings exist
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	rh := NewRecordingsHandler(db, filepath.Join(t.TempDir(), "not-created-yet"))
	r := gin.New()
	r.GET("/api/remote/recordings", rh.HandleList)

	w := httptest.NewRecorder()
	req := httptest.NewRequest(http.MethodGet, "/api/remote/recordings", nil)
	r.ServeHTTP(w, req)
	if w.Code != http.StatusOK {
		t.Fatalf("empty: got %d want 200 (%s)", w.Code, w.Body.String())
	}
	if !strings.Contains(w.Body.String(), `"data":[]`) {
		t.Errorf("empty list should be []: %s", w.Body.String())
	}
}

func TestRecordingsDownloadHappyAndAudit(t *testing.T) {
	r, dir, db := newRecordingsEnv(t, true)
	writeRecording(t, dir, "agent-1-sess-9.mjs", "session-bytes")

	w := httptest.NewRecorder()
	req := httptest.NewRequest(http.MethodGet, "/api/remote/recordings/agent-1-sess-9.mjs/download", nil)
	r.ServeHTTP(w, req)
	if w.Code != http.StatusOK {
		t.Fatalf("download: got %d want 200 (%s)", w.Code, w.Body.String())
	}
	if w.Body.String() != "session-bytes" {
		t.Errorf("download body wrong: %q", w.Body.String())
	}
	var count int64
	db.Table("audit_logs").Where("kind = ?", "desktop.recording_download").Count(&count)
	if count != 1 {
		t.Errorf("download must be audited, got %d rows", count)
	}
}

func TestResolveRecordingName(t *testing.T) {
	// Name validation is the defensive baseline: gin routing intercepts
	// URL-encoded traversal first, but the handler must not rely on the route
	// layer (internal reuse or future callers may pass names directly)
	ok := []string{"a.mjs", "agent-1-sess-9.mjs", "...mjs"}
	for _, name := range ok {
		if _, valid := resolveRecordingName(name); !valid {
			t.Errorf("name %q should be valid", name)
		}
	}
	bad := []string{"", ".", "..", "a.txt", "a/b.mjs", `a\b.mjs`, "/abs.mjs", "sub/../a.mjs", "a.mjs/../b.mjs"}
	for _, name := range bad {
		if _, valid := resolveRecordingName(name); valid {
			t.Errorf("name %q must be rejected", name)
		}
	}
}

func TestRecordingsNameValidation(t *testing.T) {
	r, dir, _ := newRecordingsEnv(t, true)
	writeRecording(t, dir, "keep.mjs", "x")

	// Invalid suffix → 400 (path where the name reaches the handler directly)
	w := httptest.NewRecorder()
	req := httptest.NewRequest(http.MethodGet, "/api/remote/recordings/a.txt/download", nil)
	r.ServeHTTP(w, req)
	if w.Code != http.StatusBadRequest {
		t.Errorf("non-mjs suffix: got %d want 400 (%s)", w.Code, w.Body.String())
	}

	// URL-encoded traversal is stopped by the gin route layer (never reaching the handler, hence never touching the filesystem)
	w2 := httptest.NewRecorder()
	req2 := httptest.NewRequest(http.MethodGet, "/api/remote/recordings/..%2F..%2Fetc%2Fpasswd.mjs/download", nil)
	r.ServeHTTP(w2, req2)
	if w2.Code == http.StatusOK {
		t.Errorf("encoded traversal must not reach handler: %d", w2.Code)
	}

	// Unknown recording → 404
	w3 := httptest.NewRecorder()
	req3 := httptest.NewRequest(http.MethodGet, "/api/remote/recordings/ghost.mjs/download", nil)
	r.ServeHTTP(w3, req3)
	if w3.Code != http.StatusNotFound {
		t.Errorf("missing recording: got %d want 404", w3.Code)
	}
}

func TestRecordingsDeleteHappyAndAudit(t *testing.T) {
	r, dir, db := newRecordingsEnv(t, true)
	full := writeRecording(t, dir, "gone.mjs", "x")

	w := httptest.NewRecorder()
	req := httptest.NewRequest(http.MethodDelete, "/api/remote/recordings/gone.mjs", nil)
	r.ServeHTTP(w, req)
	if w.Code != http.StatusOK {
		t.Fatalf("delete: got %d want 200 (%s)", w.Code, w.Body.String())
	}
	if _, err := os.Stat(full); !os.IsNotExist(err) {
		t.Errorf("recording file should be removed")
	}
	var count int64
	db.Table("audit_logs").Where("kind = ?", "desktop.recording_delete").Count(&count)
	if count != 1 {
		t.Errorf("delete must be audited, got %d rows", count)
	}

	// Deleting the same name again: 404
	w2 := httptest.NewRecorder()
	req2 := httptest.NewRequest(http.MethodDelete, "/api/remote/recordings/gone.mjs", nil)
	r.ServeHTTP(w2, req2)
	if w2.Code != http.StatusNotFound {
		t.Errorf("second delete: got %d want 404", w2.Code)
	}
}
