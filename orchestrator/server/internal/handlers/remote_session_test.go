package handlers

// Remote desktop session audit report handler tests (design §11 P1
// "audit report presentation"): persistence contract (UTC normalization /
// duration basis / terminal-state enum), multi-dimensional filtering, summary
// and group aggregation, time bucketing, pagination, SQL injection defense,
// and 500 failure paths.

import (
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"net/http/httptest"
	"testing"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// newSessionEnv builds the report routes (admin identity injected directly).
func newSessionEnv(t *testing.T) (*gin.Engine, *gorm.DB) {
	t.Helper()
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	h := NewRemoteSessionHandler(db)
	r := gin.New()
	r.GET("/api/remote/sessions", asAdmin(1), h.HandleList)
	return r, db
}

// sessionListResp is the list response (parsed per the report contract).
type sessionListResp struct {
	Success bool                    `json:"success"`
	Data    []remoteSessionResponse `json:"data"`
	Total   int64                   `json:"total"`
	Page    int                     `json:"page"`
	Size    int                     `json:"size"`
	Summary remoteSessionSummary    `json:"summary"`
	Groups  []remoteSessionGroup    `json:"groups"`
	Buckets []remoteSessionBucket   `json:"buckets"`
	Error   string                  `json:"error"`
}

func querySessions(t *testing.T, r *gin.Engine, query string) sessionListResp {
	t.Helper()
	w := httptest.NewRecorder()
	req := httptest.NewRequest(http.MethodGet, "/api/remote/sessions"+query, nil)
	r.ServeHTTP(w, req)
	if w.Code != http.StatusOK {
		t.Fatalf("sessions%s: got %d want 200 (%s)", query, w.Code, w.Body.String())
	}
	var resp sessionListResp
	if err := json.Unmarshal(w.Body.Bytes(), &resp); err != nil {
		t.Fatalf("decode %s: %v", w.Body.String(), err)
	}
	return resp
}

// seedSession inserts one session audit row (bypassing RecordRemoteSession to allow arbitrary timestamps).
func seedSession(t *testing.T, db *gorm.DB, rec models.RemoteSessionAudit) {
	t.Helper()
	if err := db.Create(&rec).Error; err != nil {
		t.Fatalf("seed session: %v", err)
	}
}

func mustTime(t *testing.T, layout, value string) time.Time {
	t.Helper()
	parsed, err := time.Parse(time.RFC3339, value)
	if err != nil {
		t.Fatalf("parse time %q: %v", value, err)
	}
	return parsed
}

// ---------- Persistence contract (RecordRemoteSession) ----------

func TestRecordRemoteSessionNormalizesAndComputesDuration(t *testing.T) {
	db := newDB(t)
	// Non-UTC input: should be normalized to UTC, with durationMs recomputed from start/end
	zone := time.FixedZone("CST", 8*3600)
	localStart := time.Date(2026, 9, 25, 20, 0, 0, 0, zone)
	localEnd := localStart.Add(90 * time.Second)

	RecordRemoteSession(db, models.RemoteSessionAudit{
		SessionID: "sess-1", AgentID: "agent-a", Operator: "alice",
		Protocol: "rdp", Host: "10.0.0.5", Port: 3389, ReadOnly: false, Record: true,
		RecordingName: "agent-a-sess-1.mjs",
		StartedAt:     localStart,
		EndedAt:       &localEnd,
		DurationMs:    0, // caller did not compute it; helper should recompute
	})

	var got models.RemoteSessionAudit
	if err := db.Where("session_id = ?", "sess-1").First(&got).Error; err != nil {
		t.Fatalf("load: %v", err)
	}
	if got.StartedAt.Location() != time.UTC {
		t.Errorf("StartedAt should be UTC, got %v", got.StartedAt.Location())
	}
	if got.EndedAt == nil || got.EndedAt.Location() != time.UTC {
		t.Errorf("EndedAt should be UTC non-nil, got %v", got.EndedAt)
	}
	if got.DurationMs != 90000 {
		t.Errorf("DurationMs: got %d want 90000", got.DurationMs)
	}
	if got.Status != models.RemoteSessionStatusClosed {
		t.Errorf("default status should be closed, got %q", got.Status)
	}
	if got.TableName() != "remote_session_audits" {
		t.Errorf("TableName: got %q", got.TableName())
	}
}

func TestRecordRemoteSessionDefaultsAndNilDB(t *testing.T) {
	db := newDB(t)
	// Missing StartedAt → use current time; EndedAt nil (failed scenario);
	// an explicitly positive DurationMs must not be overwritten
	RecordRemoteSession(db, models.RemoteSessionAudit{
		SessionID: "sess-fail", AgentID: "agent-b", Operator: "bob",
		Protocol: "ssh", Status: models.RemoteSessionStatusFailed,
		FailReason: "guacd unreachable", DurationMs: 42,
	})
	var got models.RemoteSessionAudit
	if err := db.Where("session_id = ?", "sess-fail").First(&got).Error; err != nil {
		t.Fatalf("load: %v", err)
	}
	if got.StartedAt.IsZero() {
		t.Error("StartedAt should default to now")
	}
	if got.EndedAt != nil {
		t.Errorf("EndedAt should stay nil, got %v", got.EndedAt)
	}
	if got.DurationMs != 42 {
		t.Errorf("explicit DurationMs must be kept, got %d", got.DurationMs)
	}
	if got.Status != models.RemoteSessionStatusFailed {
		t.Errorf("Status: got %q", got.Status)
	}

	// nil db must not panic (best-effort semantics)
	RecordRemoteSession(nil, models.RemoteSessionAudit{SessionID: "x"})
}

func TestRecordRemoteSessionWriteFailureIsNonFatal(t *testing.T) {
	db := newDB(t)
	// Drop the table to force a write failure: audit write failures must not interrupt the user's session flow (best-effort)
	if err := db.Migrator().DropTable(&models.RemoteSessionAudit{}); err != nil {
		t.Fatalf("drop table: %v", err)
	}
	RecordRemoteSession(db, models.RemoteSessionAudit{
		SessionID: "sess-x", AgentID: "a", Operator: "u", Protocol: "vnc", Status: "closed",
	})
	// Persistence did fail, but no panic propagated to the caller
	var count int64
	db.Model(&models.RemoteSessionAudit{}).Count(&count)
	if count != 0 {
		t.Errorf("expected no row after failed write, got %d", count)
	}
}

// ---------- List and filters ----------

func TestSessionListEmptyIsClean(t *testing.T) {
	r, _ := newSessionEnv(t)
	resp := querySessions(t, r, "")
	if resp.Total != 0 || len(resp.Data) != 0 {
		t.Fatalf("expected empty list, got total=%d data=%d", resp.Total, len(resp.Data))
	}
	// For an empty set, aggregates return [] rather than null (frontend can map directly)
	if resp.Groups == nil || resp.Buckets == nil {
		t.Errorf("groups/buckets must be [] not null: %+v", resp)
	}
	if resp.Page != 1 || resp.Size != 20 {
		t.Errorf("default paging: page=%d size=%d", resp.Page, resp.Size)
	}
}

func TestSessionListSortsByStartedAtDesc(t *testing.T) {
	r, db := newSessionEnv(t)
	base := mustTime(t, time.RFC3339, "2026-09-25T10:00:00Z")
	seedSession(t, db, models.RemoteSessionAudit{SessionID: "old", AgentID: "a", Operator: "u", Protocol: "rdp", Status: "closed", StartedAt: base, DurationMs: 1000})
	seedSession(t, db, models.RemoteSessionAudit{SessionID: "new", AgentID: "a", Operator: "u", Protocol: "rdp", Status: "closed", StartedAt: base.Add(time.Hour), DurationMs: 2000})

	resp := querySessions(t, r, "")
	if resp.Total != 2 {
		t.Fatalf("total: got %d want 2", resp.Total)
	}
	if resp.Data[0].SessionID != "new" || resp.Data[1].SessionID != "old" {
		t.Errorf("must sort started_at desc, got %s then %s", resp.Data[0].SessionID, resp.Data[1].SessionID)
	}
}

func TestSessionListFilters(t *testing.T) {
	r, db := newSessionEnv(t)
	base := mustTime(t, time.RFC3339, "2026-09-25T10:00:00Z")
	seedSession(t, db, models.RemoteSessionAudit{SessionID: "s1", AgentID: "agent-1", Operator: "alice", Protocol: "rdp", ReadOnly: false, Record: true, Status: "closed", StartedAt: base, DurationMs: 1000})
	seedSession(t, db, models.RemoteSessionAudit{SessionID: "s2", AgentID: "agent-2", Operator: "bob", Protocol: "vnc", ReadOnly: true, Status: "failed", FailReason: "guacd unreachable", StartedAt: base.Add(time.Hour), DurationMs: 0})
	seedSession(t, db, models.RemoteSessionAudit{SessionID: "s3", AgentID: "agent-1", Operator: "bob", Protocol: "ssh", ReadOnly: true, Record: true, Status: "closed", StartedAt: base.Add(2 * time.Hour), DurationMs: 3000})

	for _, tc := range []struct {
		name  string
		query string
		want  []string
	}{
		{"by agentId", "?agentId=agent-1", []string{"s1", "s3"}},
		{"by protocol", "?protocol=vnc", []string{"s2"}},
		{"by operator", "?operator=bob", []string{"s2", "s3"}},
		{"by status", "?status=failed", []string{"s2"}},
		{"by mode view", "?mode=view", []string{"s2", "s3"}},
		{"by mode control", "?mode=control", []string{"s1"}},
		{"by record", "?record=true", []string{"s1", "s3"}},
		{"combined", "?agentId=agent-1&mode=view&record=true", []string{"s3"}},
		{"start bound", "?start=2026-09-25T11:00:00Z", []string{"s2", "s3"}},
		{"end bound", "?end=2026-09-25T10:30:00Z", []string{"s1"}},
		{"start+end range", "?start=2026-09-25T10:30:00Z&end=2026-09-25T11:30:00Z", []string{"s2"}},
		{"no match", "?agentId=nope", nil},
		{"illegal mode ignored", "?mode=bogus", []string{"s1", "s2", "s3"}},
		{"record=1 aliases true", "?record=1", []string{"s1", "s3"}},
		{"record=false is not a filter", "?record=false", []string{"s1", "s2", "s3"}},
		{"illegal protocol just matches nothing", "?protocol=ftp", nil},
		{"blank values ignored", "?agentId=&operator=&status=", []string{"s1", "s2", "s3"}},
		{"illegal time ignored", "?start=not-a-time", []string{"s1", "s2", "s3"}},
	} {
		t.Run(tc.name, func(t *testing.T) {
			resp := querySessions(t, r, tc.query)
			if len(resp.Data) != len(tc.want) {
				t.Fatalf("got %d rows want %d: %+v", len(resp.Data), len(tc.want), resp.Data)
			}
			for _, want := range tc.want {
				found := false
				for _, item := range resp.Data {
					if item.SessionID == want {
						found = true
					}
				}
				if !found {
					t.Errorf("missing session %s in %+v", want, resp.Data)
				}
			}
			// Filter semantics must agree with total/summary (the most common report bug is divergence)
			if int64(len(resp.Data)) != resp.Total {
				t.Errorf("total %d != rows %d", resp.Total, len(resp.Data))
			}
		})
	}
}

func TestSessionListMapsAllColumns(t *testing.T) {
	r, db := newSessionEnv(t)
	started := mustTime(t, time.RFC3339, "2026-09-25T10:00:00Z")
	ended := started.Add(2 * time.Minute)
	seedSession(t, db, models.RemoteSessionAudit{
		SessionID: "sess-full", AgentID: "agent-x", Operator: "carol",
		Protocol: "ssh", Host: "10.0.0.9", Port: 22,
		ReadOnly: true, Record: true, RecordingName: "agent-x-sess-full.mjs",
		Status: "closed", StartedAt: started, EndedAt: &ended, DurationMs: 120000,
	})
	seedSession(t, db, models.RemoteSessionAudit{
		SessionID: "sess-fail", AgentID: "agent-y", Operator: "dave",
		Protocol: "rdp", Host: "10.0.0.8", Port: 3389,
		Status: "failed", FailReason: "guacd unreachable", StartedAt: started,
	})

	resp := querySessions(t, r, "")
	byID := map[string]remoteSessionResponse{}
	for _, item := range resp.Data {
		byID[item.SessionID] = item
	}
	full := byID["sess-full"]
	if full.ID == 0 || full.AgentID != "agent-x" || full.Operator != "carol" ||
		full.Protocol != "ssh" || full.Host != "10.0.0.9" || full.Port != 22 ||
		!full.ReadOnly || !full.Record || full.RecordingName != "agent-x-sess-full.mjs" ||
		full.DurationMs != 120000 {
		t.Errorf("column mapping incomplete: %+v", full)
	}
	if full.StartedAt != "2026-09-25T10:00:00Z" {
		t.Errorf("StartedAt RFC3339: %q", full.StartedAt)
	}
	if full.EndedAt != "2026-09-25T10:02:00Z" {
		t.Errorf("EndedAt RFC3339: %q", full.EndedAt)
	}
	// failed rows have no EndedAt / no recordingName (omitempty)
	failed := byID["sess-fail"]
	if failed.EndedAt != "" || failed.RecordingName != "" || failed.FailReason != "guacd unreachable" {
		t.Errorf("failed row mapping: %+v", failed)
	}
}

// ---------- Summary ----------

func TestSessionSummaryAggregates(t *testing.T) {
	r, db := newSessionEnv(t)
	base := mustTime(t, time.RFC3339, "2026-09-25T10:00:00Z")
	// 2 closed (view + control, one of them recorded) + 1 failed
	seedSession(t, db, models.RemoteSessionAudit{SessionID: "c1", AgentID: "a", Operator: "alice", Protocol: "rdp", ReadOnly: false, Record: true, Status: "closed", StartedAt: base, DurationMs: 5000})
	seedSession(t, db, models.RemoteSessionAudit{SessionID: "c2", AgentID: "a", Operator: "alice", Protocol: "rdp", ReadOnly: true, Status: "closed", StartedAt: base, DurationMs: 3000})
	seedSession(t, db, models.RemoteSessionAudit{SessionID: "f1", AgentID: "b", Operator: "bob", Protocol: "vnc", ReadOnly: false, Status: "failed", StartedAt: base, DurationMs: 0})

	resp := querySessions(t, r, "")
	want := remoteSessionSummary{Total: 3, Closed: 2, Failed: 1, Recorded: 1, Control: 2, ViewOnly: 1, TotalMsSum: 8000}
	if resp.Summary != want {
		t.Errorf("summary: got %+v want %+v", resp.Summary, want)
	}
	// failed duration is excluded (guacd could not even be dialed, so no pixel-plane duration)
	if resp.Summary.TotalMsSum != 8000 {
		t.Errorf("failed duration must not count: %d", resp.Summary.TotalMsSum)
	}
}

func TestSessionSummaryEmptyOnNoRows(t *testing.T) {
	r, _ := newSessionEnv(t)
	if got := querySessions(t, r, "").Summary; got != (remoteSessionSummary{}) {
		t.Errorf("empty summary should be zero value, got %+v", got)
	}
}

// ---------- Grouping ----------

func TestSessionGroupsByDimension(t *testing.T) {
	r, db := newSessionEnv(t)
	base := mustTime(t, time.RFC3339, "2026-09-25T10:00:00Z")
	seedSession(t, db, models.RemoteSessionAudit{SessionID: "1", AgentID: "a1", Operator: "alice", Protocol: "rdp", Status: "closed", StartedAt: base, DurationMs: 1000})
	seedSession(t, db, models.RemoteSessionAudit{SessionID: "2", AgentID: "a1", Operator: "alice", Protocol: "rdp", Status: "closed", StartedAt: base, DurationMs: 2000})
	seedSession(t, db, models.RemoteSessionAudit{SessionID: "3", AgentID: "a2", Operator: "bob", Protocol: "vnc", Status: "failed", StartedAt: base})

	// Default protocol
	groups := querySessions(t, r, "").Groups
	if len(groups) != 2 {
		t.Fatalf("protocol groups: got %d want 2 (%+v)", len(groups), groups)
	}
	// count descending
	if groups[0].Key != "rdp" || groups[0].Count != 2 || groups[0].MsSum != 3000 || groups[0].Failed != 0 {
		t.Errorf("rdp group: %+v", groups[0])
	}
	if groups[1].Key != "vnc" || groups[1].Failed != 1 || groups[1].MsSum != 0 {
		t.Errorf("vnc group: %+v", groups[1])
	}

	// operator
	opGroups := querySessions(t, r, "?groupBy=operator").Groups
	if len(opGroups) != 2 || opGroups[0].Key != "alice" || opGroups[0].Count != 2 {
		t.Errorf("operator groups: %+v", opGroups)
	}

	// agentId (with agent_id / agent aliases)
	for _, q := range []string{"?groupBy=agentId", "?groupBy=agent_id", "?groupBy=AGENT"} {
		ag := querySessions(t, r, q).Groups
		if len(ag) != 2 || ag[0].Key != "a1" || ag[0].Count != 2 {
			t.Errorf("agentId groups (%s): %+v", q, ag)
		}
	}

	// Invalid groupBy falls back to protocol (never concatenate user input into SQL)
	for _, q := range []string{"?groupBy=bogus", "?groupBy=", "?groupBy=id%3B+DROP+TABLE+remote_session_audits"} {
		if g := querySessions(t, r, q).Groups; len(g) != 2 || g[0].Key != "rdp" {
			t.Errorf("illegal groupBy (%s) must fall back to protocol: %+v", q, g)
		}
	}
}

// ---------- Time bucketing ----------

func TestSessionBuckets(t *testing.T) {
	r, db := newSessionEnv(t)
	seedSession(t, db, models.RemoteSessionAudit{SessionID: "d1", AgentID: "a", Operator: "u", Protocol: "rdp", Status: "closed", StartedAt: mustTime(t, time.RFC3339, "2026-09-25T10:10:00Z"), DurationMs: 1000})
	seedSession(t, db, models.RemoteSessionAudit{SessionID: "d2", AgentID: "a", Operator: "u", Protocol: "rdp", Status: "closed", StartedAt: mustTime(t, time.RFC3339, "2026-09-25T22:40:00Z"), DurationMs: 3000})
	seedSession(t, db, models.RemoteSessionAudit{SessionID: "d3", AgentID: "a", Operator: "u", Protocol: "rdp", Status: "failed", StartedAt: mustTime(t, time.RFC3339, "2026-09-26T22:00:00Z")})

	days := querySessions(t, r, "").Buckets
	if len(days) != 2 {
		t.Fatalf("day buckets: got %d want 2 (%+v)", len(days), days)
	}
	if days[0].Bucket != "2026-09-25T00:00:00Z" || days[0].Count != 2 || days[0].MsSum != 4000 {
		t.Errorf("day bucket 0: %+v", days[0])
	}
	if days[1].Bucket != "2026-09-26T00:00:00Z" || days[1].Count != 1 || days[1].Failed != 1 {
		t.Errorf("day bucket 1: %+v", days[1])
	}

	// Hour granularity: 09/25 10:00 and 22:00, 09/26 22:00 → 3 buckets
	hours := querySessions(t, r, "?bucket=hour").Buckets
	if len(hours) != 3 {
		t.Fatalf("hour buckets: got %d want 3 (%+v)", len(hours), hours)
	}
	if hours[0].Bucket != "2026-09-25T10:00:00Z" || hours[0].Count != 1 || hours[0].MsSum != 1000 {
		t.Errorf("hour bucket 0: %+v", hours[0])
	}
	// Month granularity: all three in 2026-09 → one bucket
	months := querySessions(t, r, "?bucket=month").Buckets
	if len(months) != 1 {
		t.Fatalf("month buckets: got %d want 1 (%+v)", len(months), months)
	}
	if months[0].Bucket != "2026-09-01T00:00:00Z" || months[0].Count != 3 || months[0].Failed != 1 {
		t.Errorf("month bucket: %+v", months[0])
	}
	// Week granularity: merged within the same week (%Y-W%W key)
	weeks := querySessions(t, r, "?bucket=week").Buckets
	if len(weeks) != 1 || weeks[0].Count != 3 || weeks[0].Failed != 1 {
		t.Errorf("week buckets: %+v", weeks)
	}
	// Invalid granularity falls back to day
	if g := querySessions(t, r, "?bucket=fortnight").Buckets; len(g) != 2 {
		t.Errorf("illegal bucket must fall back to day: %+v", g)
	}
}

func TestRemoteSessionBucketExprWidths(t *testing.T) {
	// Standalone assertion of the granularity allowlist (report expressions are interpolated into SQL, so the value domain must be locked down)
	for _, tc := range []struct{ raw, want string }{
		{"hour", "hour"}, {"HOUR", "hour"}, {" day ", "day"},
		{"week", "week"}, {"month", "month"}, {"", "day"}, {"nope", "day"},
	} {
		if got := remoteSessionBucketWidth(tc.raw); got != tc.want {
			t.Errorf("remoteSessionBucketWidth(%q) = %q want %q", tc.raw, got, tc.want)
		}
	}
	// Each granularity expression must be distinct (otherwise bucketing degenerates to a single bucket)
	exprs := map[string]bool{}
	for _, w := range []string{"hour", "day", "week", "month"} {
		e := remoteSessionBucketExpr(w)
		if e == "" {
			t.Fatalf("empty expr for %q", w)
		}
		if exprs[e] {
			t.Errorf("duplicate expr %q for width %q", e, w)
		}
		exprs[e] = true
	}
}

// ---------- Pagination ----------

func TestSessionListPaging(t *testing.T) {
	r, db := newSessionEnv(t)
	base := mustTime(t, time.RFC3339, "2026-09-25T10:00:00Z")
	for i := 0; i < 5; i++ {
		seedSession(t, db, models.RemoteSessionAudit{
			SessionID: fmt.Sprintf("p%d", i), AgentID: "a", Operator: "u", Protocol: "rdp",
			Status: "closed", StartedAt: base.Add(time.Duration(i) * time.Minute), DurationMs: 1000,
		})
	}

	page1 := querySessions(t, r, "?page=1&size=2")
	if len(page1.Data) != 2 || page1.Total != 5 || page1.Page != 1 || page1.Size != 2 {
		t.Fatalf("page1: %+v", page1)
	}
	// Summary/grouping are based on the full set, not the current page
	if page1.Summary.Total != 5 {
		t.Errorf("summary must cover all rows, got %d", page1.Summary.Total)
	}
	page3 := querySessions(t, r, "?page=3&size=2")
	if len(page3.Data) != 1 {
		t.Fatalf("page3 should have 1 row, got %d", len(page3.Data))
	}
	// Out-of-range pages return an empty array rather than an error
	if out := querySessions(t, r, "?page=99&size=2"); len(out.Data) != 0 || out.Total != 5 {
		t.Errorf("out-of-range page: %+v", out)
	}
	// size cap is 200
	if got := querySessions(t, r, "?size=9999").Size; got != remoteSessionPageMax {
		t.Errorf("size clamp: got %d want %d", got, remoteSessionPageMax)
	}
	// Invalid pagination parameters fall back to defaults
	bad := querySessions(t, r, "?page=-1&size=abc")
	if bad.Page != 1 || bad.Size != 20 {
		t.Errorf("illegal paging should fall back: page=%d size=%d", bad.Page, bad.Size)
	}
}

// ---------- Failure paths (500) ----------

// failNthQuery registers GORM callbacks that inject an error on the n-th
// query and return the number seen so far.
// Purpose: make each of HandleList's five failure branches — count/find/
// summary/grouping/bucketing — individually reachable. Dropping the table
// can only fail the first one (count); the other four would never be reached
// and would be dead code in coverage terms.
// Both callback chains must be hooked: in the observed gorm behavior Count/
// Find use the query chain while the three Scan-based aggregates use the row
// chain (a chain-probe case at the bottom of this file locks that fact down).
// HandleList's query order is fixed (count → find → summary → grouping →
// bucketing), so indexing by sequence precisely targets each stage.
func failNthQuery(t *testing.T, db *gorm.DB, name string, n int) *int {
	t.Helper()
	seen := 0
	inject := func(tx *gorm.DB) {
		seen++
		if seen == n {
			tx.AddError(errors.New("injected query failure"))
		}
	}
	if err := db.Callback().Query().After("gorm:query").Register(name, inject); err != nil {
		t.Fatalf("register query callback %s: %v", name, err)
	}
	if err := db.Callback().Row().After("gorm:row").Register(name, inject); err != nil {
		t.Fatalf("register row callback %s: %v", name, err)
	}
	t.Cleanup(func() {
		db.Callback().Query().Remove(name)
		db.Callback().Row().Remove(name)
	})
	return &seen
}

// seedOneSession creates one row for failure injection (table intact and row readable; only a chosen query fails).
func seedOneSession(t *testing.T, db *gorm.DB) {
	t.Helper()
	seedSession(t, db, models.RemoteSessionAudit{
		SessionID: "only", AgentID: "a", Operator: "u", Protocol: "rdp",
		Status: "closed", StartedAt: mustTime(t, time.RFC3339, "2026-09-25T10:00:00Z"), DurationMs: 1000,
	})
}

func TestSessionListReturns500WhenTableMissing(t *testing.T) {
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	// Dropping the table makes count fail immediately
	if err := db.Migrator().DropTable(&models.RemoteSessionAudit{}); err != nil {
		t.Fatalf("drop table: %v", err)
	}
	h := NewRemoteSessionHandler(db)
	r := gin.New()
	r.GET("/api/remote/sessions", h.HandleList)

	w := httptest.NewRecorder()
	req := httptest.NewRequest(http.MethodGet, "/api/remote/sessions", nil)
	r.ServeHTTP(w, req)
	if w.Code != http.StatusInternalServerError {
		t.Fatalf("got %d want 500 (%s)", w.Code, w.Body.String())
	}
	var resp sessionListResp
	if err := json.Unmarshal(w.Body.Bytes(), &resp); err != nil {
		t.Fatalf("body must be valid json: %s", w.Body.String())
	}
	if resp.Success || resp.Error == "" {
		t.Errorf("error response shape wrong: %+v", resp)
	}
}

func TestSessionListReturns500OnEachQueryStage(t *testing.T) {
	// HandleList has 5 fixed queries: 1=count 2=find 3=summary 4=grouping 5=bucketing.
	// Injecting them one at a time makes all five 500 branches reachable.
	const stageCount = 5
	for n := 1; n <= stageCount; n++ {
		t.Run(fmt.Sprintf("query stage %d", n), func(t *testing.T) {
			gin.SetMode(gin.TestMode)
			db := newDB(t)
			seedOneSession(t, db)
			seen := failNthQuery(t, db, fmt.Sprintf("fail_n%d", n), n)

			h := NewRemoteSessionHandler(db)
			r := gin.New()
			r.GET("/api/remote/sessions", asAdmin(1), h.HandleList)

			w := httptest.NewRecorder()
			req := httptest.NewRequest(http.MethodGet, "/api/remote/sessions", nil)
			r.ServeHTTP(w, req)
			if w.Code != http.StatusInternalServerError {
				t.Fatalf("stage %d: got %d want 500 (%s)", n, w.Code, w.Body.String())
			}
			if !json.Valid(w.Body.Bytes()) {
				t.Errorf("body must be valid json: %s", w.Body.String())
			}
			if n == stageCount && *seen != stageCount {
				t.Errorf("expected %d queries to run, saw %d — query order changed?", stageCount, *seen)
			}
		})
	}
}

// TestSessionQueryCallbackChains locks down the gorm callback-chain fact:
// Count/Find use the query chain while the three Scan-based aggregates use
// the row chain.
// This is not a product-behavior test; it backs failNthQuery's injection
// points — if a gorm upgrade swaps the chains, the staged injection above
// would silently degrade to "only the first two stages covered", failure
// branches would become dead code again, and the tests would still be green.
// Pinning the chain shape makes any drift immediately visible.
func TestSessionQueryCallbackChains(t *testing.T) {
	db := newDB(t)
	seedOneSession(t, db)
	var order []string
	// The two chains must be registered with **different** callback names;
	// otherwise same-named callbacks run once per chain on every query and the
	// probe cannot tell which chain fired
	if err := db.Callback().Query().After("gorm:query").Register("probe_q", func(tx *gorm.DB) {
		order = append(order, "query")
	}); err != nil {
		t.Fatalf("register query probe: %v", err)
	}
	if err := db.Callback().Row().After("gorm:row").Register("probe_r", func(tx *gorm.DB) {
		order = append(order, "row")
	}); err != nil {
		t.Fatalf("register row probe: %v", err)
	}
	t.Cleanup(func() {
		db.Callback().Query().Remove("probe_q")
		db.Callback().Row().Remove("probe_r")
	})

	var n int64
	db.Model(&models.RemoteSessionAudit{}).Count(&n)
	var rows []models.RemoteSessionAudit
	db.Model(&models.RemoteSessionAudit{}).Find(&rows)
	var agg struct{ Total int64 }
	db.Model(&models.RemoteSessionAudit{}).Select("COUNT(*) AS total").Scan(&agg)
	var groups []remoteSessionGroup
	db.Model(&models.RemoteSessionAudit{}).Select("protocol AS key, COUNT(*) AS count").Group("protocol").Scan(&groups)
	var buckets []remoteSessionBucket
	db.Model(&models.RemoteSessionAudit{}).
		Select("strftime('%Y-%m-%d', started_at) AS bucket, COUNT(*) AS count").Group("bucket").Scan(&buckets)

	want := []string{"query", "query", "row", "row", "row"}
	if fmt.Sprint(order) != fmt.Sprint(want) {
		t.Errorf("gorm callback chains changed: got %v want %v — failNthQuery injection points need syncing", order, want)
	}
}

// ---------- Route assembly (nil dependencies are not registered) ----------

func TestRemoteSessionsRouteRegistration(t *testing.T) {
	gin.SetMode(gin.TestMode)
	db := newDB(t)
	// Handler provided → route exists
	r := gin.New()
	RegisterRoutes(r, RouterDeps{DB: db, RemoteSessions: NewRemoteSessionHandler(db)})
	found := false
	for _, route := range r.Routes() {
		if route.Path == "/api/remote/sessions" && route.Method == http.MethodGet {
			found = true
		}
	}
	if !found {
		t.Error("GET /api/remote/sessions should be registered when RemoteSessions is set")
	}

	// nil → not registered (same optional assembly as Guacamole/Recordings)
	r2 := gin.New()
	RegisterRoutes(r2, RouterDeps{DB: db})
	for _, route := range r2.Routes() {
		if route.Path == "/api/remote/sessions" {
			t.Error("GET /api/remote/sessions must not be registered when RemoteSessions is nil")
		}
	}
}
