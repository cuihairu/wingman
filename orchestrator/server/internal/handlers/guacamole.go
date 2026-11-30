package handlers

// Guacamole pixel-plane gateway (docs/remote-gateway-guacamole-design.md §4/DG-2/DG-6):
// The browser ↔ server leg is WebSocket (text frames carry Guacamole instruction
// streams), and the server ↔ guacd leg is TCP (native Guacamole protocol). The data
// plane is only a bidirectional byte pipe — it does not parse instruction contents;
// protocol evolution is handled by guacamole-common-js and guacd themselves.
//
// The only exception is during the handshake (required by the protocol, not a design
// choice):
//   - After select, guacd replies with an args instruction (a list of parameter names,
//     the first being the protocol version);
//   - connect parameters must correspond to that list **position by position** (Apache
//     Guacamole protocol reference, "connect" section), so the gateway must parse the
//     args list, look up values by name, and fill them in order. Credentials exist only
//     in the gateway → guacd connect instruction and are never sent to the browser.
//
// Shares the same endpoint/ticket/deployment conventions as the cockpit project (DG-6):
// WS path /api/remote/guacamole, ticket REST /api/remote/tickets, guacd address via
// WINGMAN_GUACD_ADDR (default 127.0.0.1:4822).
//
// Egress boundary: wingman has no separate allow-list config; host always comes from
// the IP reported in the agent registry (bound at ticket issuance) — the registry
// itself is the whitelist, and the host carried by a ticket cannot be tampered with
// from the WS side (WS only trusts parameters inside the ticket).

import (
	"bufio"
	"crypto/rand"
	"encoding/hex"
	"fmt"
	"io"
	"log"
	"net"
	"net/http"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/models"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/rbac"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/remoteticket"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/vault"
	"github.com/gin-gonic/gin"
	"github.com/gorilla/websocket"
	"gorm.io/gorm"
)

// Permission points (remote-gateway-guacamole-design.md P0 "two RBAC permission points"):
// desktop:view for viewing (read-only), desktop:control for takeover (input injection).
const (
	PermDesktopView    = "desktop:view"
	PermDesktopControl = "desktop:control"
)

// guacdDialTimeout is the timeout for dialing guacd; guacamoleReadBuf is the
// guacd→WS read buffer (Guacamole instructions can contain large base64 bitmap blobs).
const (
	guacdDialTimeout = 10 * time.Second
	guacamoleReadBuf = 256 * 1024
)

// guacamoleUpgrader is the upgrader dedicated to the tunnel. Origin semantics match
// the /ws precedent: non-browser clients (no Origin) are allowed and browsers only
// same-origin — prevents cross-site WebSocket hijacking.
var guacamoleUpgrader = websocket.Upgrader{
	ReadBufferSize:  guacamoleReadBuf,
	WriteBufferSize: guacamoleReadBuf,
	// guacamole-common-js's WebSocketTunnel connects with the subprotocol "guacamole"
	// (new WebSocket(url, "guacamole")). Chrome fails a handshake where a subprotocol
	// was requested but not echoed ("Sent non-empty 'Sec-WebSocket-Protocol'
	// header but no response was received") and disconnects immediately, so the session
	// is closed by the browser the same millisecond it is established. gorilla only
	// echoes subprotocols listed in Upgrader.Subprotocols; clients that do not request
	// one (raw WS in integration tests) are unaffected.
	Subprotocols: []string{"guacamole"},
	CheckOrigin: func(r *http.Request) bool {
		origin := r.Header.Get("Origin")
		if origin == "" {
			return true
		}
		host := r.Host
		if host == "" {
			return false
		}
		// Same-origin check: Origin's authority matches Host (including port).
		return strings.HasPrefix(origin, "http://"+host) || strings.HasPrefix(origin, "https://"+host)
	},
}

// GuacamoleHandler is the pixel-plane gateway: ticket REST + WS reverse proxy to
// guacd + auditing.
type GuacamoleHandler struct {
	db        *gorm.DB
	registry  *agent.Registry
	tickets   *remoteticket.Manager
	guacdAddr string
	// drivePath is the RDP file-transfer virtual drive (path inside the guacd
	// container, design §15).
	drivePath string
	// recordingPath / recordingDir are for session recording (design §16). Both must
	// be non-empty to enable record=true tickets and recording lookup; recordingDir
	// is the server-side lookup mount point.
	recordingPath string
	recordingDir  string
	// opSessions maps ticket ID → session snapshot (§15.1 file-operation auditing:
	// the client report carries only the ticket; session/agent/operator are resolved
	// by the server and request-body fields are not trusted).
	opSessions sync.Map
}

// NewGuacamoleHandler constructs the gateway. An empty guacdAddr falls back to
// 127.0.0.1:4822; an empty drivePath falls back to /wingman-drive (aligned with the
// deployments/guacd volume mount). Empty recordingPath/recordingDir means session
// recording is disabled (record tickets return 400, lookup API returns 501,
// design §16).
func NewGuacamoleHandler(db *gorm.DB, registry *agent.Registry, tickets *remoteticket.Manager, guacdAddr, drivePath, recordingPath, recordingDir string) *GuacamoleHandler {
	if strings.TrimSpace(guacdAddr) == "" {
		guacdAddr = "127.0.0.1:4822"
	}
	if strings.TrimSpace(drivePath) == "" {
		drivePath = "/wingman-drive"
	}
	return &GuacamoleHandler{
		db:            db,
		registry:      registry,
		tickets:       tickets,
		guacdAddr:     guacdAddr,
		drivePath:     drivePath,
		recordingPath: strings.TrimSpace(recordingPath),
		recordingDir:  strings.TrimSpace(recordingDir),
	}
}

// recordingEnabled reports whether the recording pipeline is fully configured
// (guacd write path + server lookup path).
func (h *GuacamoleHandler) recordingEnabled() bool {
	return h.recordingPath != "" && h.recordingDir != ""
}

// guacProtocolPort is the agent-side default port for each protocol (endpoint
// matrix §5: RDP 3389, VNC 5900, SSH 22). The table itself lives in
// internal/vault.DefaultProtocolPort — vault storage normalization and lookup
// fallback share it; this is just a guacd-domain alias.
func guacProtocolPort(protocol string) int {
	return vault.DefaultProtocolPort(protocol)
}

// guacSupportedProtocol is the protocol set handled by Guacamole (rdp/vnc/ssh).
// guacd guarantees link consistency and absorbs front-end protocol differences (DG-2).
func guacSupportedProtocol(protocol string) bool {
	return protocol == "rdp" || protocol == "vnc" || protocol == "ssh"
}

// ---------- Guacamole protocol encoding/decoding (official format, see file header) ----------

// guacEncode encodes a Guacamole instruction: length prefix + comma separators +
// semicolon terminator. The format mirrors guacamole-common-js's Tunnel.sendMessage.
// Example: guacEncode("size", "1024", "768", "96") → "4.size,4.1024,3.768,2.96;"
func guacEncode(opcode string, args ...string) string {
	var b strings.Builder
	fmt.Fprintf(&b, "%d.%s", len(opcode), opcode)
	for _, a := range args {
		fmt.Fprintf(&b, ",%d.%s", len(a), a)
	}
	b.WriteByte(';')
	return b.String()
}

// guacParseArgs parses guacd's args response to select and returns the parameter name
// list (including the leading protocol version name — connect must have **exactly the
// same length** and correspond position by position; the version slot cannot be omitted
// because guacd hard-checks the count and silently disconnects on a mismatch). Returns
// nil for non-args instructions.
// Example: "4.args,13.VERSION_1_5_0,8.hostname,4.port;" → ["VERSION_1_5_0","hostname","port"]
func guacParseArgs(frame string) []string {
	frame = strings.TrimSuffix(frame, ";")
	if frame == "" {
		return nil
	}
	parts := strings.Split(frame, ",")
	if len(parts) == 0 || !guacExpectOpcode(parts[0], "args") {
		return nil
	}
	// parts[0] = "4.args"; parts[1:] are parameter names (the first is the version slot).
	names := make([]string, 0, len(parts)-1)
	for _, p := range parts[1:] {
		dot := strings.Index(p, ".")
		if dot <= 0 {
			continue
		}
		names = append(names, p[dot+1:])
	}
	return names
}

// guacExpectOpcode checks that the first segment has the form "N.opcode" with a
// matching opcode.
func guacExpectOpcode(segment, opcode string) bool {
	dot := strings.Index(segment, ".")
	if dot <= 0 {
		return false
	}
	n, err := strconv.Atoi(segment[:dot])
	if err != nil || n != len(opcode) || segment[dot+1:] != opcode {
		return false
	}
	return true
}

// guacParamTable builds the connect parameter table (name → value). buildConnectValues
// later reads values from it in the order of guacd's args list. Credentials come from
// ticket params and never pass through the browser again.
func guacParamTable(protocol, host string, port int, params map[string]string, width, height int, readOnly bool) map[string]string {
	table := map[string]string{
		"hostname":  host,
		"port":      strconv.Itoa(port),
		"read-only": strconv.FormatBool(readOnly),
	}
	if v := params["username"]; v != "" {
		table["username"] = v
	}
	if v := params["password"]; v != "" {
		table["password"] = v
	}
	if v := params["domain"]; v != "" {
		table["domain"] = v
	}
	switch protocol {
	case "rdp":
		// Office-scenario acceptance (design §10): color depth 32, security
		// negotiation any (NLA/TLS/RDP adaptive), ignore self-signed certificates
		// (common on intranets).
		table["security"] = "any"
		table["ignore-cert"] = "true"
		table["color-depth"] = "32"
		// Audio is explicitly disabled: the official guacd images (1.5.5/1.6.0,
		// tested on both Debian and Alpine) ship libguac without audio encoders
		// (opus/flac). RDP audio stream (RDPSND) negotiation returns NULL from
		// guac_audio_assign_encoder and immediately SIGSEGVs (crash reproduced in
		// e2e; stack: assign_encoder ← add_user ← sync_pending_user_audio).
		// Disabling audio avoids this path; audio passthrough can be revisited in
		// the control-UI phase once upstream fixes it.
		table["disable-audio"] = "true"
		// Graphics extensions (rdpgfx/RemoteFX) are likewise explicitly disabled: VNC
		// back-end servers such as xrdp do not support the GFX dynamic channel, so
		// FreeRDP hangs indefinitely waiting for GFX frames after loading rdpgfx
		// (e2e observation: CLIPRDR connected and authentication succeeded, but no
		// pixel instructions arrived for 40s). The regular bitmap pipeline (BGRX32)
		// is sufficient for office desktops and is compatible with real Windows
		// servers.
		table["disable-gfx"] = "true"
		if width > 0 && height > 0 {
			table["width"] = strconv.Itoa(width)
			table["height"] = strconv.Itoa(height)
		}
	case "vnc":
		table["color-depth"] = "32"
	}
	return table
}

// guacApplyFileTransfer sets file-transfer channel parameters (design §15/DG-8):
// SSH uses the SFTP subsystem (always enabled — having the channel does not bypass
// remote filesystem permissions; authorization still rests on SSH credentials); RDP
// uses a device-redirection virtual drive (drive-path mounted on the guacd container
// volume; upload = write to the virtual drive, download = copy into the virtual drive
// during the session, which makes guacd push a file stream); VNC has no file channel
// (impossible at the RFB protocol layer), so no parameters are injected.
func guacApplyFileTransfer(protocol string, table map[string]string, drivePath string) {
	switch protocol {
	case "ssh":
		table["enable-sftp"] = "true"
	case "rdp":
		table["enable-drive"] = "true"
		table["drive-path"] = drivePath
	}
}

// guacRecordingName builds the recording filename: {agentID}-{sessionID}.mjs. The
// agentID is sanitized against a character whitelist before entering the filename
// (the recording directory is a shared volume, so path injection must be prevented).
func guacRecordingName(agentID, sessionID string) string {
	safe := strings.Map(func(r rune) rune {
		switch {
		case r >= 'a' && r <= 'z', r >= 'A' && r <= 'Z', r >= '0' && r <= '9',
			r == '.', r == '_', r == '-':
			return r
		}
		return '_'
	}, agentID)
	if safe == "" || safe == "." || safe == ".." {
		safe = "agent"
	}
	return safe + "-" + sessionID + ".mjs"
}

// guacApplyRecording sets session-recording parameters (design §16/DG-9). Secure
// defaults: recording-include-keys=false — **never** write keystroke contents into
// recordings (a plaintext password in a recording turns an audit asset into a leak);
// mouse trails are kept (key information for troubleshooting).
// create-recording-path=true removes the need to pre-create directories at deployment.
func guacApplyRecording(table map[string]string, path, name string) {
	table["recording-path"] = path
	table["recording-name"] = name
	table["create-recording-path"] = "true"
	table["recording-include-keys"] = "false"
	table["recording-exclude-mouse"] = "false"
}

// guacApplyVersionArg handles the version-negotiation slot: if the first name in
// the list is a protocol version name (VERSION_x_y_z), write the echoed value into the
// parameter table so connect has the same length as the args list and the first
// parameter answers with the version string.
func guacApplyVersionArg(argNames []string, table map[string]string) {
	if len(argNames) > 0 && strings.HasPrefix(argNames[0], "VERSION_") {
		table[argNames[0]] = argNames[0]
	}
}

// buildConnectValues assembles connect parameters by reading values from the table
// in guacd's args order (the protocol requires the same length and positional
// correspondence; parameters we do not have are sent as empty strings).
func buildConnectValues(argNames []string, table map[string]string) []string {
	values := make([]string, 0, len(argNames))
	for _, name := range argNames {
		values = append(values, table[name])
	}
	return values
}

// guacIsInternal reports whether a frame is a tunnel-internal control instruction
// (zero-length opcode, i.e. Guacamole.Tunnel.INTERNAL_DATA_OPCODE such as ping). It
// only reads the first segment's length prefix and does not parse parameter contents.
func guacIsInternal(frame []byte) bool {
	dot := indexByte(frame, '.')
	if dot <= 0 {
		return false
	}
	n := 0
	for i := 0; i < dot; i++ {
		c := frame[i]
		if c < '0' || c > '9' {
			return false
		}
		n = n*10 + int(c-'0')
	}
	return n == 0
}

// indexByte searches a byte slice (avoids string conversion overhead).
func indexByte(b []byte, c byte) int {
	for i, x := range b {
		if x == c {
			return i
		}
	}
	return -1
}

// ---------- Ticket REST (POST /api/remote/tickets) ----------

// ticketRequest is the ticket issuance request body.
type ticketRequest struct {
	AgentID  string `json:"agentId"`
	Protocol string `json:"protocol"`
	Username string `json:"username"`
	Password string `json:"password"`
	Domain   string `json:"domain"`
	Width    int    `json:"width"`
	Height   int    `json:"height"`
	ReadOnly bool   `json:"readOnly"`
	Port     int    `json:"port"`   // 0 = protocol default port
	Record   bool   `json:"record"` // session recording (requires server-side recording config, design §16)
	// UseSaved fills missing fields from credentials saved in the vault (shortcut,
	// vault.go); values supplied explicitly in the request take precedence.
	UseSaved bool `json:"useSaved"`
}

// HandleTicketCreate issues a one-time connection ticket (valid for 5 minutes). It is
// mounted in the /api group (AuthRequired) with either desktop:view or desktop:control;
// readOnly=false (takeover) additionally requires desktop:control. host always comes
// from the IP reported in the agent registry (the registry is the whitelist; see the
// egress-boundary note in the file header).
// @Summary      Issue a remote desktop connection ticket
// @Description  Issues a one-time Guacamole connection ticket for an agent (valid 5 minutes, single use); host comes from the registry-reported IP; takeover mode additionally requires desktop:control; record=true requires both server-side recording paths to be configured
// @Tags         remote
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  ticketRequest  true  "Connection parameters (protocol: rdp/vnc/ssh)"
// @Success      200  {object}  map[string]interface{}
// @Failure      400  {object}  ErrorResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      404  {object}  ErrorResponse
// @Failure      500  {object}  ErrorResponse
// @Router       /remote/tickets [post]
func (h *GuacamoleHandler) HandleTicketCreate(c *gin.Context) {
	var req ticketRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid request body"})
		return
	}
	req.Protocol = strings.ToLower(strings.TrimSpace(req.Protocol))
	req.AgentID = strings.TrimSpace(req.AgentID)
	if !guacSupportedProtocol(req.Protocol) {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "protocol must be rdp/vnc/ssh"})
		return
	}
	// Recording requires both server-side paths (guacd write + server lookup,
	// design §16); reject at ticket issuance if not configured, rather than during
	// the handshake.
	if req.Record && !h.recordingEnabled() {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "session recording not configured (set WINGMAN_GUACD_RECORDING_PATH and WINGMAN_RECORDING_DIR)"})
		return
	}

	userIDVal, _ := c.Get("user_id")
	userID, _ := userIDVal.(uint)
	usernameVal, _ := c.Get("username")
	username, _ := usernameVal.(string)

	// Takeover (input injection) requires one more permission than viewing.
	if !req.ReadOnly {
		ok, err := rbac.HasPermission(h.db, userID, PermDesktopControl)
		if err != nil || !ok {
			c.JSON(http.StatusForbidden, gin.H{"success": false, "error": "desktop:control permission required for control mode"})
			return
		}
	}

	// Agent online check + endpoint binding (reject address-resolution failures at
	// ticket issuance, not during the handshake — design §4.4).
	info, ok := h.registry.Get(req.AgentID)
	if !ok || info == nil {
		c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "agent not found or offline"})
		return
	}
	if strings.TrimSpace(info.IP) == "" {
		c.JSON(http.StatusUnprocessableEntity, gin.H{"success": false, "error": "agent has no reported LAN address"})
		return
	}
	// The registry IP is written by handleRegister as the raw conn.RemoteAddr()
	// (including the ephemeral port), but endpoint semantics need only the address
	// part: normalize the ticket host accordingly, or the relay target becomes
	// ip:ephemeral:servicePort. Entries without a port (manual registration, bare
	// hostname) are kept as-is.
	host := info.IP
	if h, _, err := net.SplitHostPort(host); err == nil && strings.TrimSpace(h) != "" {
		host = h
	}
	port := req.Port
	if port <= 0 {
		port = guacProtocolPort(req.Protocol)
	}
	if port <= 0 || port > 65535 {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "invalid port"})
		return
	}

	// Vault shortcut (useSaved): saved credentials only fill fields missing from the
	// request — explicitly supplied values take precedence. Decrypted values go only
	// into ticket params, never into logs or audits (authSource records only the
	// source enum, the same trade-off as cockpit).
	authSource := "user"
	if req.UseSaved {
		savedUser, savedPass, savedDomain, err := VaultLookupSaved(userID, req.AgentID, req.Protocol, port)
		if err != nil {
			c.JSON(VaultErrStatus(err), gin.H{"success": false, "error": VaultErrMsg(err)})
			return
		}
		if req.Username == "" {
			req.Username = savedUser
		}
		if req.Password == "" {
			req.Password = savedPass
		}
		if req.Domain == "" {
			req.Domain = savedDomain
		}
		authSource = "saved"
	}

	params := map[string]string{
		"agent_id":  req.AgentID,
		"host":      host,
		"port":      strconv.Itoa(port),
		"protocol":  req.Protocol,
		"username":  req.Username,
		"password":  req.Password,
		"domain":    req.Domain,
		"read_only": strconv.FormatBool(req.ReadOnly),
		"record":    strconv.FormatBool(req.Record),
	}
	if req.Width > 0 {
		params["width"] = strconv.Itoa(req.Width)
	}
	if req.Height > 0 {
		params["height"] = strconv.Itoa(req.Height)
	}

	tk, err := h.tickets.GenerateTicket(userID, username, params)
	if err != nil {
		c.JSON(http.StatusInternalServerError, gin.H{"success": false, "error": "failed to issue ticket"})
		return
	}

	WriteAuditLog(h.db, username, "desktop.ticket", req.AgentID, map[string]any{
		"protocol":   req.Protocol,
		"host":       host,
		"port":       port,
		"readOnly":   req.ReadOnly,
		"record":     req.Record,
		"authSource": authSource,
	})

	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data": gin.H{
			"ticket":    tk.ID,
			"expiresAt": tk.ExpiresAt.UTC().Format(time.RFC3339),
		},
	})
}

// ---------- WS tunnel (GET /api/remote/guacamole) ----------

// GuacamoleSession is one desktop session: a browser WS ↔ guacd TCP two-hop pipe.
type GuacamoleSession struct {
	ID       string
	Username string
	Protocol string
	AgentID  string
	Host     string
	Port     int
	ReadOnly bool
	// Record indicates whether the session is being recorded (written to the audit
	// on close so reports can associate the recording).
	Record bool
	// RecordingName is the recording filename ({agentID}-{sessionID}.mjs); empty
	// when not recording.
	RecordingName string
	// TicketID is the consumed one-time ticket (§15.1 file-operation audit
	// reverse-lookup key; cleared by closeSession).
	TicketID string
	ClientWS *websocket.Conn
	guacd    net.Conn
	guacdRd  *bufio.Reader
	// relay is the target-forwarding relay (design amendment 2026-10-02): guacd
	// dials the loopback relay, and the byte stream travels through the agent-link
	// proxy protocol to the agent side, which dials the real target. Closed with the
	// session in closeSession.
	relay   *agent.GuacRelay
	Created time.Time
	writeMu sync.Mutex
	done    chan struct{}
	once    sync.Once
}

// guacTicketFromRequest extracts the ticket from two channels: URL query ?ticket=
// (preferred — guacamole-common-js's WebSocketTunnel appends connect(data) to the URL
// query and hardcodes the subprotocol "guacamole", so a custom subprotocol cannot
// carry the ticket; upstream constraint), or Sec-WebSocket-Protocol[0] (compatibility
// slot, same shape as terminal/desktop).
func guacTicketFromRequest(r *http.Request) string {
	if v := r.URL.Query().Get("ticket"); v != "" {
		return v
	}
	if protocols := r.Header.Values("Sec-WebSocket-Protocol"); len(protocols) > 0 {
		if v := strings.TrimSpace(protocols[0]); v != "" {
			return v
		}
	}
	return ""
}

// HandleWS handles the browser ↔ server leg. The ticket is the credential (WS
// cannot set custom headers, so AuthRequired is not mounted, matching the /ws
// precedent); it is single-use, and reconnecting requires a new ticket.
func (h *GuacamoleHandler) HandleWS(c *gin.Context) {
	ticketID := guacTicketFromRequest(c.Request)
	if ticketID == "" {
		c.JSON(http.StatusUnauthorized, gin.H{"success": false, "error": "missing ticket"})
		return
	}
	tk, err := h.tickets.ValidateTicket(ticketID)
	if err != nil {
		c.JSON(http.StatusUnauthorized, gin.H{"success": false, "error": "invalid or expired ticket"})
		return
	}

	host := tk.Params["host"]
	agentID := tk.Params["agent_id"]
	protocol := tk.Params["protocol"]
	readOnly, _ := strconv.ParseBool(tk.Params["read_only"])
	record, _ := strconv.ParseBool(tk.Params["record"])
	port, _ := strconv.Atoi(tk.Params["port"])
	width, _ := strconv.Atoi(tk.Params["width"])
	height, _ := strconv.Atoi(tk.Params["height"])
	if host == "" || agentID == "" || !guacSupportedProtocol(protocol) || port <= 0 {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "missing connection parameters in ticket"})
		return
	}
	// Edge case where config was removed after ticket issuance (e.g. environment
	// variables changed before a restart): downgrade a record ticket to an
	// unrecorded connection instead of rejecting it — availability takes priority,
	// and the missing recording is logged for traceability.
	if record && !h.recordingEnabled() {
		log.Printf("Guacamole: ticket requests recording but server recording disabled; continuing without recording")
		record = false
	}

	// Generate the session ID before any step that can fail: failed attempts also
	// need a unique identifier in audits (otherwise reports can only show "a failure"
	// without identifying which one).
	sessionID := newGuacSessionID()
	startedAt := time.Now()

	// Dial guacd over TCP (the guacd port is never exposed to the browser —
	// gateway reverse proxy, design §4.1).
	guacdConn, err := net.DialTimeout("tcp", h.guacdAddr, guacdDialTimeout)
	if err != nil {
		log.Printf("Guacamole: dial guacd %s failed: %v", h.guacdAddr, err)
		WriteAuditLog(h.db, tk.Username, "desktop.connect_fail", agentID, map[string]any{
			"protocol": protocol, "host": host, "port": port, "reason": "guacd unreachable",
		})
		// Also record a failed session-audit row: reports must be able to answer
		// "how many times was guacd unreachable" — with only AuditLog, aggregation
		// would have to parse JSON meta. The session ID is generated before dialing
		// so failed rows can be correlated with later retries.
		RecordRemoteSession(h.db, models.RemoteSessionAudit{
			SessionID:  sessionID,
			AgentID:    agentID,
			Operator:   tk.Username,
			Protocol:   protocol,
			Host:       host,
			Port:       port,
			ReadOnly:   readOnly,
			Record:     record,
			Status:     models.RemoteSessionStatusFailed,
			FailReason: "guacd unreachable",
			StartedAt:  startedAt,
		})
		c.JSON(http.StatusBadGateway, gin.H{"success": false, "error": "guacamole daemon unavailable"})
		return
	}

	// Target-forwarding relay: guacd does not dial the target directly (in
	// cloud/NAT setups the server and target are on different networks and this
	// always fails); it dials this session's loopback relay, and the byte stream
	// travels through the agent-link proxy protocol for the agent side to dial the
	// target. From here on, host means "address reachable from the agent side".
	// The relay must start before the WS upgrade so failures still return a clean
	// 502 JSON instead of a half-built tunnel.
	target := net.JoinHostPort(host, strconv.Itoa(port))
	relay, relayAddr, err := agent.StartGuacRelay(agentID, agent.GuacRelayPrefix+sessionID, target,
		func(aid, msgType string, data map[string]any) error {
			return agent.GuacRelaySendToAgent(h.registry, aid, msgType, data)
		})
	if err != nil {
		log.Printf("Guacamole: start target relay failed: %v", err)
		WriteAuditLog(h.db, tk.Username, "desktop.connect_fail", agentID, map[string]any{
			"protocol": protocol, "host": host, "port": port, "reason": "relay setup failed",
		})
		RecordRemoteSession(h.db, models.RemoteSessionAudit{
			SessionID:  sessionID,
			AgentID:    agentID,
			Operator:   tk.Username,
			Protocol:   protocol,
			Host:       host,
			Port:       port,
			ReadOnly:   readOnly,
			Record:     record,
			Status:     models.RemoteSessionStatusFailed,
			FailReason: "relay setup failed",
			StartedAt:  startedAt,
		})
		_ = guacdConn.Close()
		c.JSON(http.StatusBadGateway, gin.H{"success": false, "error": "target relay unavailable"})
		return
	}

	conn, err := guacamoleUpgrader.Upgrade(c.Writer, c.Request, nil)
	if err != nil {
		log.Printf("Guacamole: websocket upgrade failed: %v", err)
		_ = guacdConn.Close()
		return
	}

	// The recording filename is fixed at session establishment (unique and
	// consistent with the audit) and written to the session audit on close, so
	// reports can match it directly against the name from the recording lookup API.
	recordingName := ""
	if record {
		recordingName = guacRecordingName(agentID, sessionID)
	}

	session := &GuacamoleSession{
		ID:            sessionID,
		Username:      tk.Username,
		Protocol:      protocol,
		AgentID:       agentID,
		Host:          host,
		Port:          port,
		ReadOnly:      readOnly,
		Record:        record,
		RecordingName: recordingName,
		TicketID:      ticketID,
		ClientWS:      conn,
		guacd:         guacdConn,
		relay:         relay,
		Created:       startedAt,
		done:          make(chan struct{}),
	}

	// Send the tunnel UUID to the browser first (INTERNAL_DATA single-element frame
	// with an empty opcode): common-js calls setUUID if the first instruction is a
	// single-element internal instruction. This is a tunnel-layer instruction and is
	// not forwarded to guacd.
	session.writeWS([]byte(guacEncode("", session.ID)))

	// Handshake: select → consume and parse guacd's args list → size + connect
	// (fill parameters in list order; the protocol requires positional correspondence
	// — see the file header comment).
	hsReader := bufio.NewReaderSize(guacdConn, guacamoleReadBuf)
	if _, err := guacdConn.Write([]byte(guacEncode("select", protocol))); err != nil {
		log.Printf("Guacamole: select write failed: %v", err)
		h.closeSession(session)
		return
	}
	argsFrame, err := hsReader.ReadString(';')
	if err != nil {
		log.Printf("Guacamole: read args response failed: %v", err)
		h.closeSession(session)
		return
	}
	if width <= 0 {
		width = 1280
	}
	if height <= 0 {
		height = 800
	}
	argNames := guacParseArgs(argsFrame)
	table := guacParamTable(protocol, host, port, tk.Params, width, height, readOnly)
	// connect's hostname/port point to the loopback relay (guacd → server same-host
	// loopback → agent link → agent side dials the real target). Audits still record
	// the real target (session.Host/Port unchanged).
	if rh, rp, err := net.SplitHostPort(relayAddr); err == nil {
		table["hostname"] = rh
		table["port"] = rp
	}
	// File-transfer channel (§15) and session-recording (§16) parameters are
	// injected by name; protocols absent from the args list (e.g. VNC file
	// parameters) simply yield no value, without affecting positional correspondence.
	guacApplyFileTransfer(protocol, table, h.drivePath)
	if record {
		guacApplyRecording(table, h.recordingPath, recordingName)
	}
	// Version negotiation: the first args name is the protocol version declared by
	// guacd (e.g. VERSION_1_5_0), and connect's first parameter must answer with that
	// version string to occupy the first slot (official common-js echoes the same
	// string; the answer must not exceed the server declaration, which echoing
	// satisfies naturally). Without it, all parameters shift by one and guacd refuses
	// the connection.
	guacApplyVersionArg(argNames, table)
	connectArgs := buildConnectValues(argNames, table)
	handshake := guacEncode("size", strconv.Itoa(width), strconv.Itoa(height), "96") +
		guacEncode("connect", connectArgs...)
	if _, err := guacdConn.Write([]byte(handshake)); err != nil {
		log.Printf("Guacamole: handshake write failed: %v", err)
		h.closeSession(session)
		return
	}
	session.guacdRd = hsReader

	WriteAuditLog(h.db, tk.Username, "desktop.connect", agentID, map[string]any{
		"protocol": protocol, "host": host, "port": port,
		"session": session.ID, "readOnly": readOnly, "record": record,
	})
	log.Printf("Guacamole session created: %s -> %s:%d (%s, read-only=%v)", session.ID, host, port, protocol, readOnly)

	// Store the snapshot after the session is established (the server-side trusted
	// source for §15.1 file-operation auditing; removed by closeSession).
	h.opSessions.Store(ticketID, GuacFileOpSession{
		SessionID: sessionID,
		AgentID:   agentID,
		Protocol:  protocol,
		Username:  tk.Username,
		ReadOnly:  readOnly,
	})

	go session.guacdToWS()
	session.wsToGuacd()

	h.closeSession(session)
}

// wsToGuacd handles browser → guacd: text frames are written straight to TCP.
// Tunnel-internal instructions (ping) are echoed verbatim and not forwarded to
// guacd — common-js's WebSocketTunnel periodically sends ping and expects an
// identical response; without an echo the 15s receiveTimeout closes the tunnel.
func (gs *GuacamoleSession) wsToGuacd() {
	defer close(gs.done)
	for {
		_, data, err := gs.ClientWS.ReadMessage()
		if err != nil {
			return
		}
		if guacIsInternal(data) {
			gs.writeWS(data)
			continue
		}
		if _, err := gs.guacd.Write(data); err != nil {
			return
		}
	}
}

// guacdToWS handles guacd → browser: split on instruction boundaries (semicolons)
// and write each frame as a text frame, ensuring common-js's Tunnel receives one
// complete instruction per frame; parameter contents are not parsed.
func (gs *GuacamoleSession) guacdToWS() {
	reader := gs.guacdRd
	if reader == nil {
		reader = bufio.NewReaderSize(gs.guacd, guacamoleReadBuf)
	}
	var pending []byte
	buf := make([]byte, 32*1024)
	for {
		n, err := reader.Read(buf)
		if n > 0 {
			pending = append(pending, buf[:n]...)
			for {
				idx := indexByte(pending, ';')
				if idx < 0 {
					break
				}
				frame := pending[:idx+1]
				pending = pending[idx+1:]
				gs.writeWS(frame)
			}
		}
		if err != nil {
			if err != io.EOF {
				log.Printf("Guacamole: read from guacd failed: %v", err)
			}
			return
		}
	}
}

// writeWS writes a WS text frame in a thread-safe manner (gorilla single-writer
// constraint).
func (gs *GuacamoleSession) writeWS(payload []byte) {
	gs.writeMu.Lock()
	defer gs.writeMu.Unlock()
	_ = gs.ClientWS.WriteMessage(websocket.TextMessage, payload)
}

// closeSession performs an idempotent shutdown: WS + guacd TCP + audit completion
// (including duration, excluding passwords). The terminal session-audit row is
// written only on close (design §11 reports): no row for in-progress sessions, so
// reports do not count them into durations, and crashes do not leave dirty rows
// that never close.
func (h *GuacamoleHandler) closeSession(gs *GuacamoleSession) {
	gs.once.Do(func() {
		_ = gs.ClientWS.Close()
		_ = gs.guacd.Close()
		if gs.relay != nil {
			gs.relay.Close() // close relay listener + tear down all guacd-side connections (and notify agent to tear down its link)
		}
		if gs.TicketID != "" {
			h.opSessions.Delete(gs.TicketID)
		}
		endedAt := time.Now()
		durationMs := endedAt.Sub(gs.Created).Milliseconds()
		log.Printf("Guacamole session closed: %s", gs.ID)
		WriteAuditLog(h.db, gs.Username, "desktop.close", gs.AgentID, map[string]any{
			"protocol": gs.Protocol, "host": gs.Host, "port": gs.Port,
			"session":    gs.ID,
			"durationMs": durationMs,
		})
		RecordRemoteSession(h.db, models.RemoteSessionAudit{
			SessionID:     gs.ID,
			AgentID:       gs.AgentID,
			Operator:      gs.Username,
			Protocol:      gs.Protocol,
			Host:          gs.Host,
			Port:          gs.Port,
			ReadOnly:      gs.ReadOnly,
			Record:        gs.Record,
			RecordingName: gs.RecordingName,
			Status:        models.RemoteSessionStatusClosed,
			StartedAt:     gs.Created,
			EndedAt:       &endedAt,
			DurationMs:    durationMs,
		})
	})
}

// newGuacSessionID generates a session ID (16 bytes from crypto/rand as hex; no
// uuid dependency).
func newGuacSessionID() string {
	buf := make([]byte, 16)
	if _, err := rand.Read(buf); err != nil {
		return fmt.Sprintf("sess-%d", time.Now().UnixNano())
	}
	return hex.EncodeToString(buf)
}

// GuacFileOpSession is the session snapshot for file-operation auditing (§15.1):
// client reports carry only the ticket ID, from which the server resolves the
// trusted session/agent/operator; similar fields in the request body are ignored.
type GuacFileOpSession struct {
	SessionID string
	AgentID   string
	Protocol  string
	Username  string
	ReadOnly  bool
}

// ResolveFileOpSession resolves the session snapshot by ticket ID. Tickets are
// single-use and consumed on WS connect, but the snapshot lives independently until
// the session closes — reports arrive during the connection and normally resolve;
// if not found (process restart / session already closed), return false and let the
// caller record the audit without a session (degrade, do not reject).
func (h *GuacamoleHandler) ResolveFileOpSession(ticketID string) (GuacFileOpSession, bool) {
	if v, ok := h.opSessions.Load(ticketID); ok {
		s, _ := v.(GuacFileOpSession)
		return s, true
	}
	return GuacFileOpSession{}, false
}
