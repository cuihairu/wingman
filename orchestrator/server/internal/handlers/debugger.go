package handlers

import (
	"net/http"
	"strconv"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/gin-gonic/gin"
)

// Default EmmyLua debug port (runtime agent.toml [debugger].listen_port).
const defaultDebugPort = 9966

// DebugHandler debugger information endpoints.
//
// Wingman's Lua debugging is based on EmmyLua: VSCode connects directly to the runtime's
// debug port (default 9966) and is **not** proxied through the Go server. Reason: the debug
// protocol is a bidirectional stream (breakpoints/stepping/variables), which does not fit
// the dashboard → Go server → runtime agent request/response model; architecturally the
// dashboard only connects to the Go server, while the runtime is an outbound agent with no
// reverse-dial channel to carry the debug stream.
//
// Therefore the connect/command/breakpoints endpoints return a structured "direct attach mode"
// explanation rather than a placeholder 501.
type DebugHandler struct {
	registry *agent.Registry
}

func NewDebugHandler(registry *agent.Registry) *DebugHandler {
	return &DebugHandler{registry: registry}
}

type agentDebugEndpoint struct {
	AgentID   string `json:"agentId" example:"agent-001"`
	Hostname  string `json:"hostname" example:"game-pc"`
	IP        string `json:"ip" example:"10.0.0.5"`
	Status    string `json:"status" example:"online"`
	Host      string `json:"host" example:"10.0.0.5"`
	Port      int    `json:"port" example:"9966"`
	Endpoint  string `json:"endpoint" example:"10.0.0.5:9966"`
	Reachable bool   `json:"reachable" example:"true"`
}

// DirectAttachResponse fixed "direct attach mode" response (HTTP 501).
// The dashboard uses this to show direct-attach instructions instead of treating it as a crash error.
type DirectAttachResponse struct {
	Success bool `json:"success" example:"false"`
	// always direct_attach
	Mode string `json:"mode" example:"direct_attach"`
	// explains that the debug protocol is not proxied through the server
	Error string `json:"error" example:"EmmyLua debugging is not proxied through the server. Use VSCode EmmyLua to attach directly to the runtime debug port."`
	// name of the operation that triggered this rejection
	Operation string `json:"operation" example:"connect"`
	// entry point for fetching each agent's debug endpoint
	Hint string `json:"hint" example:"GET /api/debugger/info returns each agent's debug endpoint and a VSCode launch.json snippet."`
	// recommended VSCode extension
	VSCodeExtension string `json:"vscodeExtension" example:"tangzx.emmylua"`
}

// DebuggerInfoResponse debugger information response (direct-attach mode explanation + per-agent endpoints + launch.json snippet)
type DebuggerInfoResponse struct {
	Success bool `json:"success" example:"true"`
	// always direct_attach
	Mode string `json:"mode" example:"direct_attach"`
	// runtime default debug port
	DefaultPort int `json:"defaultPort" example:"9966"`
	// mode explanation
	Description string `json:"description" example:"Lua debugging via EmmyLua: VSCode attaches directly to the runtime debug port."`
	// recommended VSCode extension
	VSCodeExtension string `json:"vscodeExtension" example:"tangzx.emmylua"`
	// VSCode launch.json snippet
	LaunchConfig map[string]any `json:"launchConfig"`
	// debug endpoints for each agent
	Agents []agentDebugEndpoint `json:"agents"`
}

// directAttachError returns the unified structured "direct attach mode" response (HTTP 501).
// The dashboard uses this to show instructions instead of treating it as a crash error.
func directAttachError(operation string) (int, gin.H) {
	return http.StatusNotImplemented, gin.H{
		"success":         false,
		"mode":            "direct_attach",
		"error":           "EmmyLua debugging is not proxied through the server. Use VSCode EmmyLua to attach directly to the runtime debug port.",
		"operation":       operation,
		"hint":            "GET /api/debugger/info returns each agent's debug endpoint and a VSCode launch.json snippet.",
		"vscodeExtension": "tangzx.emmylua",
	}
}

// HandleDebuggerInfo returns the debug-mode explanation and each agent's debug endpoint + VSCode config.
// GET /api/debugger/info
// @Summary      Debugger info (direct attach mode)
// @Description  EmmyLua debugging uses VSCode directly against the runtime debug port (default 9966), with no server proxy; returns each agent's host:port, reachability, and launch.json snippet; admin role only
// @Tags         debugger
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  DebuggerInfoResponse
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse "non-admin role"
// @Router       /debugger/info [get]
func (h *DebugHandler) HandleDebuggerInfo(c *gin.Context) {
	endpoints := make([]agentDebugEndpoint, 0)
	if h.registry != nil {
		for _, a := range h.registry.List() {
			host := firstNonEmpty(a.IP, a.Hostname, "127.0.0.1")
			endpoints = append(endpoints, agentDebugEndpoint{
				AgentID:   a.AgentID,
				Hostname:  a.Hostname,
				IP:        a.IP,
				Status:    string(a.Status),
				Host:      host,
				Port:      defaultDebugPort,
				Endpoint:  formatHostPort(host, defaultDebugPort),
				Reachable: a.Status == agent.StatusOnline || a.Status == agent.StatusIdle || a.Status == agent.StatusBusy,
			})
		}
	}

	c.JSON(http.StatusOK, gin.H{
		"success":         true,
		"mode":            "direct_attach",
		"defaultPort":     defaultDebugPort,
		"description":     "Lua debugging via EmmyLua: VSCode attaches directly to the runtime debug port. The orchestrator does not proxy the debug protocol.",
		"vscodeExtension": "tangzx.emmylua",
		"launchConfig": gin.H{
			"type":    "emmylua",
			"request": "attach",
			"name":    "Attach to Wingman",
			"host":    "localhost",
			"port":    defaultDebugPort,
			"ext":     []string{".lua", ".lua.txt"},
		},
		"agents": endpoints,
	})
}

// HandleDebuggerConnect debugger connection (direct attach mode, not proxied by the server)
// @Summary      Debugger connect (direct attach mode)
// @Description  The debug protocol is a bidirectional stream (breakpoints/stepping/variables), which does not fit the request/response model; fixed 501 with VSCode direct-attach instructions; admin role only
// @Tags         debugger
// @Produce      json
// @Security     BearerAuth
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse "non-admin role"
// @Failure      501  {object}  DirectAttachResponse
// @Router       /debugger/connect [post]
func (h *DebugHandler) HandleDebuggerConnect(c *gin.Context) {
	code, body := directAttachError("connect")
	c.JSON(code, body)
}

// HandleDebuggerCommand debug command (direct attach mode)
// @Summary      Debugger command (direct attach mode)
// @Description  Debug commands are executed by VSCode directly against the runtime, with no server proxy; fixed 501 with direct-attach instructions; admin role only
// @Tags         debugger
// @Produce      json
// @Security     BearerAuth
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse "non-admin role"
// @Failure      501  {object}  DirectAttachResponse
// @Router       /debugger/command [post]
func (h *DebugHandler) HandleDebuggerCommand(c *gin.Context) {
	code, body := directAttachError("command")
	c.JSON(code, body)
}

// HandleDebuggerGetBreakpoints get breakpoints (direct attach mode)
// @Summary      Get breakpoints (direct attach mode)
// @Description  Breakpoints are managed by VSCode directly against the runtime, with no server proxy; fixed 501 with direct-attach instructions; admin role only
// @Tags         debugger
// @Produce      json
// @Security     BearerAuth
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse "non-admin role"
// @Failure      501  {object}  DirectAttachResponse
// @Router       /debugger/breakpoints [get]
func (h *DebugHandler) HandleDebuggerGetBreakpoints(c *gin.Context) {
	code, body := directAttachError("get_breakpoints")
	c.JSON(code, body)
}

// HandleDebuggerSetBreakpoints set breakpoints (direct attach mode)
// @Summary      Set breakpoints (direct attach mode)
// @Description  Breakpoints are managed by VSCode directly against the runtime, with no server proxy; fixed 501 with direct-attach instructions; admin role only
// @Tags         debugger
// @Produce      json
// @Security     BearerAuth
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse "non-admin role"
// @Failure      501  {object}  DirectAttachResponse
// @Router       /debugger/breakpoints [post]
func (h *DebugHandler) HandleDebuggerSetBreakpoints(c *gin.Context) {
	code, body := directAttachError("set_breakpoints")
	c.JSON(code, body)
}

func firstNonEmpty(values ...string) string {
	for _, v := range values {
		if v != "" {
			return v
		}
	}
	return ""
}

func formatHostPort(host string, port int) string {
	return host + ":" + strconv.Itoa(port)
}
