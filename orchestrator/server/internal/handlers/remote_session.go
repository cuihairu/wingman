package handlers

// Remote desktop session audit report (design §8 Security Model "audit" clause + §11 P1 "audit report presentation").
//
// Division of labor with AuditLog (different audiences; both are essential):
//   - AuditLog: append-only event stream, one event per row, meta is JSON. Answers
//     "who did what at what time" for line-by-line compliance review (already available via /api/audit).
//   - This report: structured, aggregable columns. Answers "who took over this
//     machine for how long this month, how many recordings, how many failures",
//     for operations to see trends. Aggregating over JSON meta is slow and brittle,
//     hence a dedicated table (models.RemoteSessionAudit).
//
// Write timing: a single terminal-state row (closed / failed) is written when the
// session **ends**. In-progress sessions are not written — otherwise the report
// would count "sessions not yet ended" in duration and counts, and crashes would
// leave dirty rows that never close. The tradeoff is that "how many people are
// watching right now" cannot be obtained from this report (that is real-time state,
// the registry's responsibility, not audit's).
//
// Permissions: queries use desktop:view (same level as recording search — viewers
// can see the report, controllers get no extra permission, since the report itself
// grants no control capability). No new RBAC codes.

import (
	"log"
	"net/http"
	"strings"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// remoteSessionPageMax maximum page size (aligned with the audit endpoint's 200).
const remoteSessionPageMax = 200

// RemoteSessionHandler session audit report queries.
type RemoteSessionHandler struct {
	db *gorm.DB
}

// NewRemoteSessionHandler constructs a handler.
func NewRemoteSessionHandler(db *gorm.DB) *RemoteSessionHandler {
	return &RemoteSessionHandler{db: db}
}

// remoteSessionResponse list row (column names follow the frontend camelCase convention).
type remoteSessionResponse struct {
	ID            uint   `json:"id"`
	SessionID     string `json:"sessionId"`
	AgentID       string `json:"agentId"`
	Operator      string `json:"operator"`
	Protocol      string `json:"protocol"`
	Host          string `json:"host"`
	Port          int    `json:"port"`
	ReadOnly      bool   `json:"readOnly"`
	Record        bool   `json:"record"`
	RecordingName string `json:"recordingName,omitempty"`
	Status        string `json:"status"`
	FailReason    string `json:"failReason,omitempty"`
	StartedAt     string `json:"startedAt"`
	EndedAt       string `json:"endedAt,omitempty"`
	DurationMs    int64  `json:"durationMs"`
}

// remoteSessionSummary single-row summary (overview at the top of the report).
type remoteSessionSummary struct {
	Total      int64 `json:"total"`
	Closed     int64 `json:"closed"`
	Failed     int64 `json:"failed"`
	Recorded   int64 `json:"recorded"`
	Control    int64 `json:"control"`    // control sessions (readOnly=false) count
	ViewOnly   int64 `json:"viewOnly"`   // view-only sessions count
	TotalMsSum int64 `json:"totalMsSum"` // duration sum (closed sessions only)
}

// remoteSessionBucket time-bucket aggregation (trend chart data source).
type remoteSessionBucket struct {
	// bucket start (RFC3339 UTC)
	Bucket string `json:"bucket"`
	Count  int64  `json:"count"`
	Failed int64  `json:"failed"`
	MsSum  int64  `json:"msSum"`
}

// remoteSessionGroup dimension aggregation (distribution by protocol/operator/machine).
type remoteSessionGroup struct {
	Key    string `json:"key"`
	Count  int64  `json:"count"`
	MsSum  int64  `json:"msSum"`
	Failed int64  `json:"failed"`
}

// HandleList GET /api/remote/sessions: paginated, multi-dimension filtered session audit list.
// @Summary      Remote desktop session audit list
// @Description  Paginated query of ended Guacamole remote desktop session audits (descending by start time), with filters by agent/protocol/operator/mode/recording/status/time range; returns report data with total, groups, and summary
// @Tags         remote
// @Produce      json
// @Security     BearerAuth
// @Param        page      query  int     false  "page number"                         default(1)
// @Param        size      query  int     false  "page size (max 200)"                 default(20)
// @Param        agentId   query  string  false  "filter by target agent"
// @Param        protocol  query  string  false  "filter by protocol (rdp/vnc/ssh)"
// @Param        operator  query  string  false  "filter by operator"
// @Param        status    query  string  false  "filter by status (closed/failed)"
// @Param        mode      query  string  false  "filter by mode: view=view-only / control=takeover"
// @Param        record    query  bool    false  "only sessions with a recording"
// @Param        start     query  string  false  "start time (RFC3339)"
// @Param        end       query  string  false  "end time (RFC3339)"
// @Param        groupBy   query  string  false  "grouping dimension: protocol/operator/agentId (default protocol)"
// @Success      200  {object}  map[string]interface{}
// @Failure      401  {object}  ErrorResponse
// @Failure      500  {object}  ErrorResponse
// @Router       /remote/sessions [get]
func (h *RemoteSessionHandler) HandleList(c *gin.Context) {
	page := parsePositiveInt(c.Query("page"), 1)
	size := parsePositiveInt(c.Query("size"), 20)
	if size > remoteSessionPageMax {
		size = remoteSessionPageMax
	}

	query := h.db.Model(&models.RemoteSessionAudit{}).Order("started_at desc, id desc")
	query = applyRemoteSessionFilters(query, c)

	var total int64
	if err := query.Count(&total).Error; err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to count remote sessions"})
		return
	}

	var rows []models.RemoteSessionAudit
	if err := query.Offset((page - 1) * size).Limit(size).Find(&rows).Error; err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to load remote sessions"})
		return
	}

	items := make([]remoteSessionResponse, 0, len(rows))
	for _, row := range rows {
		item := remoteSessionResponse{
			ID:            row.ID,
			SessionID:     row.SessionID,
			AgentID:       row.AgentID,
			Operator:      row.Operator,
			Protocol:      row.Protocol,
			Host:          row.Host,
			Port:          row.Port,
			ReadOnly:      row.ReadOnly,
			Record:        row.Record,
			RecordingName: row.RecordingName,
			Status:        row.Status,
			FailReason:    row.FailReason,
			StartedAt:     row.StartedAt.UTC().Format(time.RFC3339),
			DurationMs:    row.DurationMs,
		}
		if row.EndedAt != nil {
			item.EndedAt = row.EndedAt.UTC().Format(time.RFC3339)
		}
		items = append(items, item)
	}

	// Summary and grouping are based on the **full filtered result set** (not affected by pagination) — the report
	// needs the total for the interval, not "the total for this page".
	summaryQuery := h.db.Model(&models.RemoteSessionAudit{})
	summaryQuery = applyRemoteSessionFilters(summaryQuery, c)
	summary := remoteSessionSummary{}
	if err := remoteSessionAggregate(summaryQuery, &summary); err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to summarize remote sessions"})
		return
	}

	groupQuery := h.db.Model(&models.RemoteSessionAudit{})
	groupQuery = applyRemoteSessionFilters(groupQuery, c)
	groups, err := remoteSessionGrouped(groupQuery, remoteSessionGroupColumn(c.Query("groupBy")))
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to group remote sessions"})
		return
	}

	bucketQuery := h.db.Model(&models.RemoteSessionAudit{})
	bucketQuery = applyRemoteSessionFilters(bucketQuery, c)
	buckets, err := remoteSessionBuckets(bucketQuery, remoteSessionBucketWidth(c.Query("bucket")))
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to bucket remote sessions"})
		return
	}

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data":    items,
		"total":   total,
		"page":    page,
		"size":    size,
		"summary": summary,
		"groups":  groups,
		"buckets": buckets,
	})
}

// applyRemoteSessionFilters translates query parameters into where clauses (shared by the list/summary/group/
// bucket queries, so all parts of the report use the same criteria — divergent criteria are the most common
// source of report errors).
func applyRemoteSessionFilters(query *gorm.DB, c *gin.Context) *gorm.DB {
	if v := strings.TrimSpace(c.Query("agentId")); v != "" {
		query = query.Where("agent_id = ?", v)
	}
	if v := strings.ToLower(strings.TrimSpace(c.Query("protocol"))); v != "" {
		query = query.Where("protocol = ?", v)
	}
	if v := strings.TrimSpace(c.Query("operator")); v != "" {
		query = query.Where("operator = ?", v)
	}
	if v := strings.ToLower(strings.TrimSpace(c.Query("status"))); v != "" {
		query = query.Where("status = ?", v)
	}
	// mode=view/control is UI semantics (view-only/takeover), mapped to the read_only boolean column;
	// invalid values are ignored rather than rejected — report parameters must not break the whole page query.
	switch strings.ToLower(strings.TrimSpace(c.Query("mode"))) {
	case "view":
		query = query.Where("read_only = ?", true)
	case "control":
		query = query.Where("read_only = ?", false)
	}
	if v := strings.ToLower(strings.TrimSpace(c.Query("record"))); v == "true" || v == "1" {
		query = query.Where("record = ?", true)
	}
	if start := parseRFC3339(c.Query("start")); !start.IsZero() {
		query = query.Where("started_at >= ?", start)
	}
	if end := parseRFC3339(c.Query("end")); !end.IsZero() {
		query = query.Where("started_at <= ?", end)
	}
	return query
}

// remoteSessionGroupColumn grouping dimension allowlist (column names come from user input and must be
// allowlisted before being spliced into SQL; invalid values fall back to protocol).
func remoteSessionGroupColumn(raw string) string {
	switch strings.ToLower(strings.TrimSpace(raw)) {
	case "operator":
		return "operator"
	case "agentid", "agent_id", "agent":
		return "agent_id"
	default:
		return "protocol"
	}
}

// remoteSessionBucketWidth time bucket granularity: hour/day/week/month. Invalid values fall back to day.
// Uses SQLite strftime to truncate by UTC (started_at is stored in UTC).
func remoteSessionBucketWidth(raw string) string {
	switch strings.ToLower(strings.TrimSpace(raw)) {
	case "hour":
		return "hour"
	case "week":
		return "week"
	case "month":
		return "month"
	default:
		return "day"
	}
}

// remoteSessionBucketExpr strftime format for each granularity.
func remoteSessionBucketExpr(width string) string {
	switch width {
	case "hour":
		return "%Y-%m-%dT%H:00:00Z"
	case "week":
		// SQLite's %W is the week number with Monday as the first day; strftime itself does not
		// provide an ISO week start, so "year + week number" is used to build a stable comparable
		// key (for grouping only, not for display).
		return "%Y-W%W"
	case "month":
		return "%Y-%m-01T00:00:00Z"
	default:
		return "%Y-%m-%dT00:00:00Z"
	}
}

// remoteSessionAggregate summary (single table scan + conditional counts, avoiding N queries).
func remoteSessionAggregate(query *gorm.DB, out *remoteSessionSummary) error {
	type aggRow struct {
		Total      int64
		Closed     int64
		Failed     int64
		Recorded   int64
		Control    int64
		ViewOnly   int64
		TotalMsSum int64
	}
	var row aggRow
	err := query.Session(&gorm.Session{}).
		Select(`COUNT(*) AS total,
			COALESCE(SUM(CASE WHEN status = 'closed' THEN 1 ELSE 0 END), 0) AS closed,
			COALESCE(SUM(CASE WHEN status = 'failed' THEN 1 ELSE 0 END), 0) AS failed,
			COALESCE(SUM(CASE WHEN record = 1 THEN 1 ELSE 0 END), 0) AS recorded,
			COALESCE(SUM(CASE WHEN read_only = 0 THEN 1 ELSE 0 END), 0) AS control,
			COALESCE(SUM(CASE WHEN read_only = 1 THEN 1 ELSE 0 END), 0) AS view_only,
			COALESCE(SUM(CASE WHEN status = 'closed' THEN duration_ms ELSE 0 END), 0) AS total_ms_sum`).
		Scan(&row).Error
	if err != nil {
		return err
	}
	*out = remoteSessionSummary(row)
	return nil
}

// remoteSessionGrouped dimension aggregation: count / duration sum / failures, descending by count.
func remoteSessionGrouped(query *gorm.DB, column string) ([]remoteSessionGroup, error) {
	var rows []remoteSessionGroup
	err := query.Session(&gorm.Session{}).
		Select(column + ` AS key,
			COUNT(*) AS count,
			COALESCE(SUM(CASE WHEN status = 'closed' THEN duration_ms ELSE 0 END), 0) AS ms_sum,
			COALESCE(SUM(CASE WHEN status = 'failed' THEN 1 ELSE 0 END), 0) AS failed`).
		Group(column).
		Order("count DESC, key ASC").
		Scan(&rows).Error
	if err != nil {
		return nil, err
	}
	if rows == nil {
		rows = []remoteSessionGroup{}
	}
	return rows, nil
}

// remoteSessionBuckets time-trend bucketing.
func remoteSessionBuckets(query *gorm.DB, width string) ([]remoteSessionBucket, error) {
	expr := remoteSessionBucketExpr(width)
	var rows []remoteSessionBucket
	err := query.Session(&gorm.Session{}).
		Select(`strftime('` + expr + `', started_at) AS bucket,
			COUNT(*) AS count,
			COALESCE(SUM(CASE WHEN status = 'failed' THEN 1 ELSE 0 END), 0) AS failed,
			COALESCE(SUM(CASE WHEN status = 'closed' THEN duration_ms ELSE 0 END), 0) AS ms_sum`).
		Group("bucket").
		Order("bucket ASC").
		Scan(&rows).Error
	if err != nil {
		return nil, err
	}
	if rows == nil {
		rows = []remoteSessionBucket{}
	}
	return rows, nil
}

// RecordRemoteSession writes one terminal-state session audit row (called by the gateway when a session ends).
//
// A single entry point instead of letting callers call db.Create directly: the field-filling rules
// (UTC normalization, duration semantics, terminal-state enum) are part of the audit contract, and
// scattering them across call sites would eventually diverge.
// A DB write failure only logs and does not block session closure — a failed audit write must not
// leave the user's session stuck.
func RecordRemoteSession(db *gorm.DB, rec models.RemoteSessionAudit) {
	if db == nil {
		return
	}
	if rec.StartedAt.IsZero() {
		rec.StartedAt = time.Now().UTC()
	} else {
		rec.StartedAt = rec.StartedAt.UTC()
	}
	if rec.EndedAt != nil {
		ended := rec.EndedAt.UTC()
		rec.EndedAt = &ended
	}
	// Recompute duration from the end time: the caller's durationMs may be 0 (a failed
	// session has no pixel-surface duration), so this guarantees closed rows always
	// have an aggregable duration.
	if rec.EndedAt != nil && rec.DurationMs <= 0 {
		rec.DurationMs = rec.EndedAt.Sub(rec.StartedAt).Milliseconds()
	}
	if rec.Status == "" {
		rec.Status = models.RemoteSessionStatusClosed
	}
	if err := db.Create(&rec).Error; err != nil {
		// Do not swallow: missing audit records must be discoverable. The logging matches the
		// best-effort semantics of the existing WriteAuditLog (does not block the main flow),
		// but leaves an explicit trace.
		log.Printf("RemoteSession: audit write failed (session=%s): %v", rec.SessionID, err)
	}
}
