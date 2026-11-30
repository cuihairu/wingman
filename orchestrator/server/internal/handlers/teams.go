package handlers

import (
	"net/http"
	"sort"
	"strings"

	agentPkg "github.com/cuihaitao/wingman/orchestrator/server/internal/agent"
	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/gin-gonic/gin"
	"gorm.io/gorm"
)

// CreateTeamRequest create-team request body
type CreateTeamRequest struct {
	// team name (required)
	Name string `json:"name" binding:"required" example:"night-farm"`
	// team description
	Description string `json:"description" example:"night-time farming squad"`
}

// TeamMessageRequest team-wide inbox push request body
// @Description Enqueue one inbox.message for every "device-bound" member of the team
// @Description The push is delivered in real time to online agents via the TeamManager notification callback; offline members' messages stay in the in-memory buffer.
type TeamMessageRequest struct {
	// MessageType message type (free-form string; the runtime inbox module dispatches callbacks by it)
	MessageType string `json:"messageType" binding:"required" example:"system.notice"`
	// Payload message body (passed through unchanged to the runtime inbox queue)
	Payload map[string]any `json:"payload" example:"{\"title\":\"maintenance window\"}"`
}

// TeamMessageResult push result for a single member
type TeamMessageResult struct {
	// MemberID team member ID
	MemberID string `json:"memberId"`
	// AgentID agent ID bound to the member (empty when no device is bound)
	AgentID string `json:"agentId,omitempty"`
	// MsgID inbox message ID after enqueue
	MsgID string `json:"msgId,omitempty"`
	// Skipped skip reason (given when the member has no bound device)
	Skipped string `json:"skipped,omitempty"`
}

// TeamMessageSummary team push summary
type TeamMessageSummary struct {
	// TeamID target team
	TeamID string `json:"teamId"`
	// Total total member count (including members without a bound device)
	Total int `json:"total"`
	// Delivered number of enqueued messages
	Delivered int `json:"delivered"`
	// Skipped number of skipped members (no bound device)
	Skipped int `json:"skipped"`
	// Results per-member results (ascending by memberID)
	Results []TeamMessageResult `json:"results"`
}

// TeamHandler team handler: provides team creation, querying, and team-wide inbox
// push endpoints for multi-agent collaboration (runtime team.join). Team runtime state is
// held by TeamManager inside FrameListener (agent channel); this handler only adapts the HTTP surface.
type TeamHandler struct {
	db      *gorm.DB
	teamMgr *agentPkg.TeamManager
}

// NewTeamHandler creates a team handler
func NewTeamHandler(db *gorm.DB, teamMgr *agentPkg.TeamManager) *TeamHandler {
	return &TeamHandler{db: db, teamMgr: teamMgr}
}

// teamView team external view: TeamManager.InfoOf base fields + member-to-device mapping.
func (h *TeamHandler) teamView(teamID string) (map[string]any, error) {
	info, err := h.teamMgr.GetTeamInfo(teamID)
	if err != nil {
		return nil, err
	}
	agents, aerr := h.teamMgr.GetMemberAgents(teamID)
	if aerr != nil {
		return nil, aerr
	}
	info["memberAgents"] = agents
	return info, nil
}

// HandleCreate create a team
// @Summary      Create team
// @Description  Creates a multi-agent collaboration team; the creator (currently logged-in user) becomes the leader; runtime agents then join the team via team.join (teamId + memberId + agentId). Requires agents:manage permission
// @Tags         teams
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        request  body  CreateTeamRequest  true  "team info"
// @Success      200  {object}  map[string]interface{} "data.teamId is the new team ID"
// @Failure      400  {object}  ErrorResponse "malformed request body or empty name"
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /teams [post]
func (h *TeamHandler) HandleCreate(c *gin.Context) {
	var req CreateTeamRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "team name is required"})
		return
	}

	name := strings.TrimSpace(req.Name)
	if name == "" {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "team name is required"})
		return
	}

	// The creator is the leader: leaderID is the currently logged-in username; leaderAgentID
	// is initially empty and is later associated by the runtime agent via team.join with memberId + agentId.
	_, actor, _ := middleware.GetCurrentUser(c)
	team := h.teamMgr.CreateTeamNamed(name, req.Description, actor, "")
	WriteAuditLog(h.db, actor, "team.create", team.TeamID, map[string]any{"name": name})

	// Format the freshly created team object directly (InfoOf); looking the team up by teamID
	// cannot fail here, so no unreachable error branch is introduced.
	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data":    h.teamMgr.InfoOf(team),
	})
}

// HandleList team list
// @Summary      Team list
// @Description  Lists all teams (ascending by teamId), including member-device mappings; team runtime state is held
// @Description  by the TeamManager in the agent channel and is lost on service restart, so this reflects only the current online view. Requires agents:manage permission
// @Tags         teams
// @Produce      json
// @Security     BearerAuth
// @Success      200  {object}  map[string]interface{} "data is an array of team views"
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Router       /teams [get]
func (h *TeamHandler) HandleList(c *gin.Context) {
	c.JSON(http.StatusOK, gin.H{
		"success": true,
		"data":    h.teamMgr.ListTeams(),
	})
}

// HandleGet team details
// @Summary      Team details
// @Description  View of a single team (base fields + the memberAgents member-to-device mapping). Requires agents:manage permission
// @Tags         teams
// @Produce      json
// @Security     BearerAuth
// @Param        teamId  path  string  true  "team ID"
// @Success      200  {object}  map[string]interface{} "data is the team view"
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      404  {object}  ErrorResponse "team does not exist (or has been disbanded)"
// @Router       /teams/{teamId} [get]
func (h *TeamHandler) HandleGet(c *gin.Context) {
	teamID := c.Param("teamId")
	view, err := h.teamView(teamID)
	if err != nil {
		c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "team not found"})
		return
	}
	c.JSON(http.StatusOK, gin.H{"success": true, "data": view})
}

// HandleSendMessage team-wide inbox push
// @Summary      Deliver an inbox message to all team members
// @Description  Resolves the team's member-to-device mapping and enqueues one inbox.message for each device-bound member
// @Description  (the TeamManager notification callback pushes it to online agents in real time; offline members keep it in the in-memory buffer);
// @Description  members without a bound device are recorded in skipped. Requires agents:manage permission
// @Tags         teams
// @Accept       json
// @Produce      json
// @Security     BearerAuth
// @Param        teamId  path  string  true  "team ID"
// @Param        request body  TeamMessageRequest true "message type and message body"
// @Success      200  {object}  map[string]interface{} "data is the per-member push summary"
// @Failure      400  {object}  ErrorResponse "malformed request body or empty messageType"
// @Failure      401  {object}  ErrorResponse
// @Failure      403  {object}  ErrorResponse
// @Failure      404  {object}  ErrorResponse "team does not exist (or has been disbanded)"
// @Router       /teams/{teamId}/messages [post]
func (h *TeamHandler) HandleSendMessage(c *gin.Context) {
	teamID := c.Param("teamId")
	var req TeamMessageRequest
	if err := c.ShouldBindJSON(&req); err != nil {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "messageType is required"})
		return
	}
	if strings.TrimSpace(req.MessageType) == "" {
		c.JSON(http.StatusBadRequest, gin.H{"success": false, "error": "messageType is required"})
		return
	}

	agents, err := h.teamMgr.GetMemberAgents(teamID)
	if err != nil {
		c.JSON(http.StatusNotFound, gin.H{"success": false, "error": "team not found"})
		return
	}

	// Member results are output ascending by memberID (map iteration is unordered)
	members := make([]string, 0, len(agents))
	for memberID := range agents {
		members = append(members, memberID)
	}
	sort.Strings(members)

	payload := req.Payload
	if payload == nil {
		payload = map[string]any{}
	}
	summary := TeamMessageSummary{
		TeamID:  teamID,
		Total:   len(members),
		Results: make([]TeamMessageResult, 0, len(members)),
	}
	for _, memberID := range members {
		agentID := agents[memberID]
		if strings.TrimSpace(agentID) == "" {
			// Members without a bound device (human members) are not enqueued against an empty agentID,
			// avoiding inbox pollution
			summary.Results = append(summary.Results, TeamMessageResult{
				MemberID: memberID,
				Skipped:  "no device bound",
			})
			summary.Skipped++
			continue
		}
		msgID := h.teamMgr.SendMessageToAgent(agentID, req.MessageType, payload)
		summary.Results = append(summary.Results, TeamMessageResult{
			MemberID: memberID,
			AgentID:  agentID,
			MsgID:    msgID,
		})
		summary.Delivered++
	}

	_, actor, _ := middleware.GetCurrentUser(c)
	WriteAuditLog(h.db, actor, "team.message_push", teamID, map[string]any{
		"messageType": req.MessageType,
		"total":       summary.Total,
		"delivered":   summary.Delivered,
		"skipped":     summary.Skipped,
	})

	c.JSON(http.StatusOK, gin.H{"success": true, "data": summary})
}
