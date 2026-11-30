package agent

import (
	"fmt"
	"log"
	"sort"
	"sync"
	"time"
)

// ========== Team Management ==========

// TeamInfo holds team information
type TeamInfo struct {
	TeamID      string
	Name        string
	Description string
	LeaderID    string
	Members     map[string]string // memberID -> agentID
	State       string            // "idle", "voting", "working"
	CreatedAt   time.Time
	UpdatedAt   time.Time
	mu          sync.RWMutex
}

// VoteInfo holds vote information
type VoteInfo struct {
	VoteID     string
	TeamID     string
	ProposerID string
	Subject    string
	Responses  map[string]string // memberID -> response
	CreatedAt  time.Time
	Deadline   time.Time
	Active     bool
	mu         sync.RWMutex
}

// InboxMessage is an inbox message
type InboxMessage struct {
	MsgID string
	// Seq is a globally monotonically increasing sequence number; GetMessages uses it
	// to emit messages in order (inbox FIFO semantics; the underlying map iterates in
	// random order, so explicit sorting is required).
	Seq       int64
	AgentID   string
	Type      string
	Payload   map[string]any
	Timestamp time.Time
	Acked     bool
}

// MessageNotifier is the inbox message notification callback: invoked synchronously
// after a message is enqueued, to deliver messages to online agents in real time.
// The callback is invoked while TeamManager's internal lock (tm.mu) is held, so the
// implementation must not re-enter any TeamManager method that acquires tm.mu
// (FrameListener's lock order is tm.mu → FrameListener.mu → agentConn.mu).
type MessageNotifier func(agentID string, msg *InboxMessage)

// TeamManager is the team manager
type TeamManager struct {
	teams      map[string]*TeamInfo
	votes      map[string]*VoteInfo
	inboxes    map[string]map[string]*InboxMessage // agentID -> msgID -> message
	notifier   MessageNotifier
	mu         sync.RWMutex
	nextTeamID int64
	nextVoteID int64
	nextMsgID  int64
}

// NewTeamManager creates a team manager
func NewTeamManager() *TeamManager {
	return &TeamManager{
		teams:      make(map[string]*TeamInfo),
		votes:      make(map[string]*VoteInfo),
		inboxes:    make(map[string]map[string]*InboxMessage),
		nextTeamID: 1,
		nextVoteID: 1,
		nextMsgID:  1,
	}
}

// CreateTeam creates a team
func (tm *TeamManager) CreateTeam(leaderID, leaderAgentID string) *TeamInfo {
	tm.mu.Lock()
	defer tm.mu.Unlock()

	teamID := fmt.Sprintf("team_%d", tm.nextTeamID)
	tm.nextTeamID++

	team := &TeamInfo{
		TeamID:    teamID,
		LeaderID:  leaderID,
		Members:   make(map[string]string),
		State:     "idle",
		CreatedAt: time.Now(),
		UpdatedAt: time.Now(),
	}
	team.Members[leaderID] = leaderAgentID

	tm.teams[teamID] = team

	log.Printf("[Team] Created team %s with leader %s", teamID, leaderID)
	return team
}

// CreateTeamNamed creates a team with a name/description (used by the Dashboard HTTP endpoint);
// the creator becomes the leader. The runtime agent subsequently joins the team via
// team.join (teamId + memberId + agentId).
func (tm *TeamManager) CreateTeamNamed(name, description, leaderID, leaderAgentID string) *TeamInfo {
	team := tm.CreateTeam(leaderID, leaderAgentID)

	tm.mu.Lock()
	team.mu.Lock()
	team.Name = name
	team.Description = description
	team.UpdatedAt = time.Now()
	team.mu.Unlock()
	tm.mu.Unlock()

	return team
}

// SetMessageNotifier registers the inbox message notification callback (called when
// wiring up FrameListener, to deliver newly enqueued messages to online agents in
// real time; pass nil to unregister).
func (tm *TeamManager) SetMessageNotifier(n MessageNotifier) {
	tm.mu.Lock()
	defer tm.mu.Unlock()
	tm.notifier = n
}

// JoinTeam adds a member to a team
func (tm *TeamManager) JoinTeam(teamID, memberID, agentID string) error {
	tm.mu.Lock()
	defer tm.mu.Unlock()

	team, ok := tm.teams[teamID]
	if !ok {
		return fmt.Errorf("team not found")
	}

	team.mu.Lock()
	defer team.mu.Unlock()

	if _, exists := team.Members[memberID]; exists {
		return fmt.Errorf("already a member")
	}

	team.Members[memberID] = agentID
	team.UpdatedAt = time.Now()

	log.Printf("[Team] Member %s (agent %s) joined team %s", memberID, agentID, teamID)

	// Notify all team members
	for mid, aid := range team.Members {
		if mid == memberID {
			// Send a join confirmation to the new member
			tm.sendToInbox(aid, map[string]any{
				"type":     "team.joined",
				"teamId":   teamID,
				"leaderId": team.LeaderID,
				"memberId": memberID,
				"members":  tm.getMemberListLocked(team),
			})
		} else {
			// Notify other members that a new member joined
			tm.sendToInbox(aid, map[string]any{
				"type":     "team.member_joined",
				"teamId":   teamID,
				"memberId": memberID,
			})
		}
	}

	return nil
}

// LeaveTeam removes a member from a team
func (tm *TeamManager) LeaveTeam(teamID, memberID string) error {
	tm.mu.Lock()
	defer tm.mu.Unlock()

	team, ok := tm.teams[teamID]
	if !ok {
		return fmt.Errorf("team not found")
	}

	team.mu.Lock()
	defer team.mu.Unlock()

	agentID, exists := team.Members[memberID]
	if !exists {
		return fmt.Errorf("not a member")
	}

	delete(team.Members, memberID)
	team.UpdatedAt = time.Now()

	// Send a leave confirmation
	tm.sendToInbox(agentID, map[string]any{
		"type":   "team.left",
		"teamId": teamID,
	})

	// Notify the other members
	for _, aid := range team.Members {
		tm.sendToInbox(aid, map[string]any{
			"type":     "team.member_left",
			"teamId":   teamID,
			"memberId": memberID,
		})
	}

	log.Printf("[Team] Member %s left team %s", memberID, teamID)

	// Disband the team if it has no members left
	if len(team.Members) == 0 {
		delete(tm.teams, teamID)
		log.Printf("[Team] Disbanded empty team %s", teamID)
	}

	return nil
}

// CreateVote creates a vote
func (tm *TeamManager) CreateVote(teamID, proposerID, subject string, timeout time.Duration) (*VoteInfo, error) {
	tm.mu.Lock()
	defer tm.mu.Unlock()

	team, ok := tm.teams[teamID]
	if !ok {
		return nil, fmt.Errorf("team not found")
	}

	team.mu.RLock()
	_, isMember := team.Members[proposerID]
	team.mu.RUnlock()

	if !isMember {
		return nil, fmt.Errorf("not a team member")
	}

	voteID := fmt.Sprintf("vote_%d", tm.nextVoteID)
	tm.nextVoteID++

	vote := &VoteInfo{
		VoteID:     voteID,
		TeamID:     teamID,
		ProposerID: proposerID,
		Subject:    subject,
		Responses:  make(map[string]string),
		CreatedAt:  time.Now(),
		Deadline:   time.Now().Add(timeout),
		Active:     true,
	}

	tm.votes[voteID] = vote

	// Update the team state
	team.mu.Lock()
	team.State = "voting"
	team.UpdatedAt = time.Now()
	team.mu.Unlock()

	// Notify all team members
	team.mu.RLock()
	members := make(map[string]string)
	for k, v := range team.Members {
		members[k] = v
	}
	team.mu.RUnlock()

	for _, agentID := range members {
		tm.sendToInbox(agentID, map[string]any{
			"type":       "team.vote_started",
			"voteId":     voteID,
			"teamId":     teamID,
			"proposerId": proposerID,
			"subject":    subject,
			"deadline":   vote.Deadline.UnixMilli(),
		})
	}

	log.Printf("[Team] Created vote %s in team %s: %s", voteID, teamID, subject)

	// Start the timeout check
	go tm.monitorVote(voteID, timeout)

	return vote, nil
}

// CastVote casts a vote
func (tm *TeamManager) CastVote(voteID, memberID, response string) error {
	tm.mu.Lock()
	defer tm.mu.Unlock()

	vote, ok := tm.votes[voteID]
	if !ok {
		return fmt.Errorf("vote not found")
	}

	vote.mu.Lock()

	if !vote.Active {
		vote.mu.Unlock()
		return fmt.Errorf("vote is not active")
	}

	if time.Now().After(vote.Deadline) {
		vote.Active = false
		vote.mu.Unlock()
		return fmt.Errorf("vote has expired")
	}

	vote.Responses[memberID] = response
	responseCount := len(vote.Responses)
	vote.mu.Unlock()

	log.Printf("[Team] Member %s cast vote for %s: %s", memberID, voteID, response)

	// Check whether everyone has voted
	team, ok := tm.teams[vote.TeamID]
	if !ok {
		return nil
	}

	team.mu.RLock()
	memberCount := len(team.Members)
	team.mu.RUnlock()

	if responseCount >= memberCount {
		return tm.endVoteLocked(voteID)
	}

	return nil
}

// endVote ends a vote
func (tm *TeamManager) endVote(voteID string) error {
	tm.mu.Lock()
	defer tm.mu.Unlock()
	return tm.endVoteLocked(voteID)
}

// endVoteLocked ends a vote (the caller must already hold tm.mu).
// Locked paths such as CastVote must use this variant to avoid deadlock from re-locking.
func (tm *TeamManager) endVoteLocked(voteID string) error {
	vote, ok := tm.votes[voteID]
	if !ok {
		return fmt.Errorf("vote not found")
	}

	vote.mu.Lock()
	vote.Active = false
	responses := make(map[string]string)
	for k, v := range vote.Responses {
		responses[k] = v
	}
	vote.mu.Unlock()

	// Update the team state
	var members map[string]string
	if team, ok := tm.teams[vote.TeamID]; ok {
		team.mu.Lock()
		team.State = "idle"
		team.UpdatedAt = time.Now()
		team.mu.Unlock()

		// Notify all members of the vote result
		team.mu.RLock()
		members = make(map[string]string)
		for k, v := range team.Members {
			members[k] = v
		}
		team.mu.RUnlock()
	}

	result := map[string]any{
		"voteId":    voteID,
		"teamId":    vote.TeamID,
		"subject":   vote.Subject,
		"result":    responses,
		"active":    false,
		"timestamp": time.Now().UnixMilli(),
	}

	for _, agentID := range members {
		tm.sendToInbox(agentID, map[string]any{
			"type":   "team.vote_ended",
			"voteId": voteID,
			"result": result,
		})
	}

	log.Printf("[Team] Vote %s ended with %d responses", voteID, len(responses))

	// Clean up the ended vote
	delete(tm.votes, voteID)

	return nil
}

// monitorVote monitors the vote timeout
func (tm *TeamManager) monitorVote(voteID string, timeout time.Duration) {
	time.Sleep(timeout + 100*time.Millisecond) // Slightly over-wait to ensure all votes have been processed

	tm.mu.RLock()
	vote, exists := tm.votes[voteID]
	if !exists {
		tm.mu.RUnlock()
		return
	}
	tm.mu.RUnlock()

	vote.mu.RLock()
	active := vote.Active
	vote.mu.RUnlock()

	if active {
		tm.endVote(voteID)
	}
}

// getMemberList returns the member list (helper function)
func (tm *TeamManager) getMemberList(team *TeamInfo) []string {
	team.mu.RLock()
	defer team.mu.RUnlock()

	return tm.getMemberListLocked(team)
}

// getMemberListLocked returns the member list (the caller must already hold team.mu).
// Locked paths such as JoinTeam must use this variant to avoid deadlock from re-locking.
func (tm *TeamManager) getMemberListLocked(team *TeamInfo) []string {
	members := make([]string, 0, len(team.Members))
	for memberID := range team.Members {
		members = append(members, memberID)
	}
	return members
}

// ========== Inbox Management ==========

// SendMessageToAgent sends a message to the specified agent's inbox
func (tm *TeamManager) SendMessageToAgent(agentID, msgType string, payload map[string]any) string {
	tm.mu.Lock()
	defer tm.mu.Unlock()
	return tm.sendMessageToAgentLocked(agentID, msgType, payload)
}

// sendMessageToAgentLocked writes to the inbox when the caller already holds tm.mu.
// Locked paths such as JoinTeam/LeaveTeam/CreateVote/endVote must use this variant
// to avoid deadlock from re-locking via sendToInbox → SendMessageToAgent.
func (tm *TeamManager) sendMessageToAgentLocked(agentID, msgType string, payload map[string]any) string {
	seq := tm.nextMsgID
	msgID := fmt.Sprintf("msg_%d", seq)
	tm.nextMsgID++

	msg := &InboxMessage{
		MsgID:     msgID,
		Seq:       seq,
		AgentID:   agentID,
		Type:      msgType,
		Payload:   payload,
		Timestamp: time.Now(),
		Acked:     false,
	}

	if _, ok := tm.inboxes[agentID]; !ok {
		tm.inboxes[agentID] = make(map[string]*InboxMessage)
	}

	tm.inboxes[agentID][msgID] = msg

	log.Printf("[Inbox] Sent message %s to agent %s (type: %s)", msgID, agentID, msgType)

	// Notify listeners (FrameListener) to deliver inbox.message in real time; when the
	// agent is offline, FrameListener keeps the message buffered in memory.
	// The callback runs synchronously while tm.mu is held, so implementations must not
	// re-enter any locking method on TeamManager.
	if tm.notifier != nil {
		tm.notifier(agentID, msg)
	}

	return msgID
}

// sendToInbox is an internal helper (the caller must already hold tm.mu)
func (tm *TeamManager) sendToInbox(agentID string, data map[string]any) {
	msgID := tm.sendMessageToAgentLocked(agentID, data["type"].(string), data)

	// Add msgId to the data
	data["msgId"] = msgID
	data["timestamp"] = time.Now().UnixMilli()
}

// GetMessages returns an agent's pending messages
func (tm *TeamManager) GetMessages(agentID string, limit int) []map[string]any {
	tm.mu.Lock()
	defer tm.mu.Unlock()

	if _, ok := tm.inboxes[agentID]; !ok {
		return []map[string]any{}
	}

	// Collect unacknowledged messages in ascending Seq (enqueue order): the underlying
	// map iterates in random order, but the inbox must preserve FIFO semantics so agents
	// can consume messages in order.
	pending := make([]*InboxMessage, 0, len(tm.inboxes[agentID]))
	for _, msg := range tm.inboxes[agentID] {
		if !msg.Acked {
			pending = append(pending, msg)
		}
	}
	sort.Slice(pending, func(i, j int) bool { return pending[i].Seq < pending[j].Seq })

	messages := make([]map[string]any, 0, len(pending))
	for _, msg := range pending {
		if len(messages) >= limit {
			break
		}
		messages = append(messages, map[string]any{
			"msgId":     msg.MsgID,
			"type":      msg.Type,
			"payload":   msg.Payload,
			"timestamp": msg.Timestamp.UnixMilli(),
		})
	}

	return messages
}

// AckMessage acknowledges a message
func (tm *TeamManager) AckMessage(agentID, msgID string) error {
	tm.mu.Lock()
	defer tm.mu.Unlock()

	if inbox, ok := tm.inboxes[agentID]; ok {
		if msg, ok := inbox[msgID]; ok {
			msg.Acked = true
			log.Printf("[Inbox] Message %s acknowledged by agent %s", msgID, agentID)
			return nil
		}
	}
	return fmt.Errorf("message not found")
}

// ReportMessage handles a task completion report
func (tm *TeamManager) ReportMessage(agentID, msgID string, result map[string]any) error {
	tm.mu.Lock()
	defer tm.mu.Unlock()

	// Delete the processed message
	if inbox, ok := tm.inboxes[agentID]; ok {
		if _, ok := inbox[msgID]; ok {
			delete(inbox, msgID)
			log.Printf("[Inbox] Message %s reported complete by agent %s", msgID, agentID)
			return nil
		}
	}
	return fmt.Errorf("message not found")
}

// GetTeamInfo returns team information
func (tm *TeamManager) GetTeamInfo(teamID string) (map[string]any, error) {
	tm.mu.RLock()
	team, ok := tm.teams[teamID]
	tm.mu.RUnlock()

	if !ok {
		return nil, fmt.Errorf("team not found")
	}

	return tm.InfoOf(team), nil
}

// ListTeams returns the public views of all teams (sorted by teamId ascending, for Dashboard
// list rendering). The view shape matches GetTeamInfo; teams disbanded during iteration are skipped.
func (tm *TeamManager) ListTeams() []map[string]any {
	tm.mu.RLock()
	ids := make([]string, 0, len(tm.teams))
	for id := range tm.teams {
		ids = append(ids, id)
	}
	tm.mu.RUnlock()

	// RWMutex is not reentrant: release the team table lock first, then fetch the views
	// one by one (InfoOf takes team.mu)
	sort.Strings(ids)
	views := make([]map[string]any, 0, len(ids))
	for _, id := range ids {
		if info, err := tm.GetTeamInfo(id); err == nil {
			views = append(views, info)
		}
	}
	return views
}

// InfoOf formats a team object as a public response view (field shape matches GetTeamInfo).
// It is a standalone method so HTTP handlers can format a just-created team object directly --
// looking it up by teamID at that point would only add an unreachable error branch.
func (tm *TeamManager) InfoOf(team *TeamInfo) map[string]any {
	team.mu.RLock()
	defer team.mu.RUnlock()

	members := make([]string, 0, len(team.Members))
	for memberID := range team.Members {
		members = append(members, memberID)
	}

	return map[string]any{
		"teamId":      team.TeamID,
		"name":        team.Name,
		"description": team.Description,
		"leaderId":    team.LeaderID,
		"members":     members,
		"state":       team.State,
		"createdAt":   team.CreatedAt.UnixMilli(),
		"updatedAt":   team.UpdatedAt.UnixMilli(),
	}
}

// GetMemberAgents returns the team's memberID -> agentID mapping
func (tm *TeamManager) GetMemberAgents(teamID string) (map[string]string, error) {
	tm.mu.RLock()
	defer tm.mu.RUnlock()

	team, ok := tm.teams[teamID]
	if !ok {
		return nil, fmt.Errorf("team not found")
	}

	team.mu.RLock()
	defer team.mu.RUnlock()

	agents := make(map[string]string, len(team.Members))
	for memberID, agentID := range team.Members {
		agents[memberID] = agentID
	}
	return agents, nil
}

// RemoveAgent cleans up all team state for the specified agent: clears its buffered inbox
// messages and removes its membership from all teams; teams left with no members are
// disbanded. The remaining members receive a team.member_left inbox notification (sent
// outside the lock to avoid deadlocking on tm.mu). Called by FrameListener when an agent
// disconnects.
func (tm *TeamManager) RemoveAgent(agentID string) {
	type leaveNotice struct {
		teamID   string
		memberID string
		remains  []string // agentIDs of the remaining members
	}
	var notices []leaveNotice

	tm.mu.Lock()

	delete(tm.inboxes, agentID)

	for teamID, team := range tm.teams {
		team.mu.Lock()
		leavingMember := ""
		for memberID, aid := range team.Members {
			if aid == agentID {
				delete(team.Members, memberID)
				leavingMember = memberID
			}
		}
		if leavingMember != "" {
			team.UpdatedAt = time.Now()
			notice := leaveNotice{teamID: teamID, memberID: leavingMember}
			for _, aid := range team.Members {
				notice.remains = append(notice.remains, aid)
			}
			notices = append(notices, notice)
		}
		team.mu.Unlock()

		if leavingMember != "" && len(team.Members) == 0 {
			delete(tm.teams, teamID)
			log.Printf("[Team] Disbanded empty team %s after agent %s disconnected", teamID, agentID)
		}
	}

	tm.mu.Unlock()

	// Send member-left notifications outside the lock (SendMessageToAgent re-acquires it)
	for _, n := range notices {
		for _, aid := range n.remains {
			tm.SendMessageToAgent(aid, "team.member_left", map[string]any{
				"type":     "team.member_left",
				"teamId":   n.teamID,
				"memberId": n.memberID,
			})
		}
	}
}

// FindMemberByAgent looks up a team's memberID by agentID
func (tm *TeamManager) FindMemberByAgent(teamID, agentID string) (string, bool) {
	tm.mu.RLock()
	defer tm.mu.RUnlock()

	team, ok := tm.teams[teamID]
	if !ok {
		return "", false
	}

	team.mu.RLock()
	defer team.mu.RUnlock()

	for memberID, aid := range team.Members {
		if aid == agentID {
			return memberID, true
		}
	}
	return "", false
}

// GetVoteInfo returns vote information
func (tm *TeamManager) GetVoteInfo(voteID string) (map[string]any, error) {
	tm.mu.RLock()
	defer tm.mu.RUnlock()

	vote, ok := tm.votes[voteID]
	if !ok {
		return nil, fmt.Errorf("vote not found")
	}

	vote.mu.RLock()
	defer vote.mu.RUnlock()

	responses := make(map[string]string)
	for k, v := range vote.Responses {
		responses[k] = v
	}

	return map[string]any{
		"voteId":     vote.VoteID,
		"teamId":     vote.TeamID,
		"proposerId": vote.ProposerID,
		"subject":    vote.Subject,
		"responses":  responses,
		"active":     vote.Active,
		"deadline":   vote.Deadline.UnixMilli(),
		"createdAt":  vote.CreatedAt.UnixMilli(),
	}, nil
}
