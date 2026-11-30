package agent

import (
	"encoding/base64"
	"encoding/json"
	"fmt"
	"io"
	"log"
	"strings"
)

// readLoop is the sole reader from the TCP connection.
// It dispatches Response frames to the matching SendCommand caller;
// all other frames are handled inline.
func (ac *agentConn) readLoop() {
	defer func() {
		ac.conn.Close()

		// Fail any pending commands so their goroutines don't hang.
		ac.mu.Lock()
		for seq, p := range ac.pending {
			p.ch <- &messageOrError{err: fmt.Errorf("connection closed")}
			delete(ac.pending, seq)
		}
		ac.mu.Unlock()

		ac.listener.mu.Lock()
		delete(ac.listener.conns, ac.id)
		ac.listener.mu.Unlock()

		if agentID := ac.getAgentID(); agentID != "" {
			ac.listener.registry.Unregister(agentID)
			// Clear this agent's inbox buffer and team membership (if the connection dropped
			// before messages were delivered, no state should linger).
			// Only clear when no other active connection is still registered under the same
			// agentID, so a reconnect race cannot let the old connection's defer wipe the
			// new session's state.
			if !ac.listener.hasOtherConnForAgent(agentID, ac.id) {
				if tm := ac.listener.GetTeamManager(); tm != nil {
					tm.RemoveAgent(agentID)
				}
			}
		}
		log.Printf("[FrameListener] Connection closed: %s", ac.id)
	}()

	for {
		select {
		case <-ac.listener.stopCh:
			return
		default:
		}

		header, err := ac.readMsgHeader()
		if err != nil {
			if err != io.EOF {
				log.Printf("[FrameListener] Read header error: %v", err)
			}
			return
		}

		if header.Length > maxResponseSize {
			log.Printf("[FrameListener] Message too large: %d", header.Length)
			return
		}

		body := make([]byte, header.Length)
		if header.Length > 0 {
			if _, err := io.ReadFull(ac.conn, body); err != nil {
				log.Printf("[FrameListener] Read body error: %v", err)
				return
			}
		}

		// If this is a Response with a sequence number, dispatch to the caller.
		// Note: Sequence can be 0 for the first command, so check for Response type only.
		if header.Type == Response {
			ac.dispatchResponse(header.Sequence, body)
			continue
		}

		ac.handleMessage(header, body)
	}
}

// dispatchResponse delivers a response frame to the waiting SendCommand.
func (ac *agentConn) dispatchResponse(seq uint32, body []byte) {
	var msg map[string]any
	if err := json.Unmarshal(body, &msg); err != nil {
		// Still deliver the error so the caller doesn't hang.
		ac.mu.Lock()
		if p, ok := ac.pending[seq]; ok {
			p.ch <- &messageOrError{err: fmt.Errorf("json parse error: %w", err)}
		}
		ac.mu.Unlock()
		return
	}

	ac.mu.Lock()
	p, ok := ac.pending[seq]
	ac.mu.Unlock()

	if ok {
		p.ch <- &messageOrError{msg: msg}
	} else {
		log.Printf("[FrameListener] Orphan response for seq %d", seq)
	}
}

// handleMessage processes inbound messages that are not command responses.
func (ac *agentConn) handleMessage(header *MessageHeader, body []byte) {
	switch header.Type {
	case Notify:
		ac.handleNotify(body)
	case Request:
		ac.handleRequest(header, body)
	default:
		log.Printf("[FrameListener] Unknown message type: %d", header.Type)
	}
}

// handleNotify processes Notify messages.
func (ac *agentConn) handleNotify(body []byte) {
	if len(body) == 4 && string(body) == "PING" {
		ac.sendPong()
		if agentID := ac.getAgentID(); agentID != "" {
			ac.listener.registry.UpdateHeartbeat(agentID)
		}
		return
	}

	var msg map[string]any
	if err := json.Unmarshal(body, &msg); err != nil {
		log.Printf("[FrameListener] JSON parse error: %v", err)
		return
	}

	msgType, _ := msg["type"].(string)

	switch msgType {
	case "agent.register":
		ac.handleRegister(msg)
	case "agent.heartbeat":
		ac.handleHeartbeat(msg)
	case "agent.event":
		ac.handleEvent(msg)
	case "inbox.register":
		ac.handleInboxRegister(msg)
	case "inbox.heartbeat":
		ac.handleInboxHeartbeat(msg)
	case "inbox.ack":
		ac.handleInboxAck(msg)
	case "inbox.report":
		ac.handleInboxReport(msg)
	case "team.join":
		ac.handleTeamJoin(msg)
	case "team.leave":
		ac.handleTeamLeave(msg)
	case "team.vote_create":
		ac.handleTeamVoteCreate(msg)
	case "team.vote_cast":
		ac.handleTeamVoteCast(msg)
	case "team.status_report":
		ac.handleTeamStatusReport(msg)
	case "team.broadcast":
		ac.handleTeamBroadcast(msg)
	case "proxy.data":
		ac.handleProxyData(msg)
	case "proxy.close":
		ac.handleProxyClose(msg)
	case "proxy.error":
		ac.handleProxyError(msg)
	default:
		log.Printf("[FrameListener] Unknown notify type: %s", msgType)
	}
}

// handleProxyData handles agent → server proxy data frames. Routes by proxyId prefix to the
// corresponding relay (guac: → forwarded to the Guacamole target); data is base64. Unknown
// prefixes are logged and dropped — future consumers such as port forwarding can extend
// routing here, mirroring cockpit's proxyMgr.
func (ac *agentConn) handleProxyData(msg map[string]any) {
	proxyID, _ := msg["proxyId"].(string)
	connID, _ := msg["connId"].(string)
	dataB64, _ := msg["data"].(string)
	if proxyID == "" || connID == "" {
		log.Printf("[FrameListener] proxy.data missing proxyId/connId")
		return
	}
	if !strings.HasPrefix(proxyID, GuacRelayPrefix) {
		log.Printf("[FrameListener] proxy.data for unknown prefix: %s", proxyID)
		return
	}
	data, err := base64.StdEncoding.DecodeString(dataB64)
	if err != nil {
		log.Printf("[FrameListener] proxy.data bad base64 for %s: %v", connID, err)
		return
	}
	if err := guacRelayDeliver(proxyID, connID, data); err != nil {
		log.Printf("[FrameListener] proxy.data deliver %s: %v", connID, err)
	}
}

// handleProxyClose handles agent-side closes (target disconnection/write error).
func (ac *agentConn) handleProxyClose(msg map[string]any) {
	proxyID, _ := msg["proxyId"].(string)
	connID, _ := msg["connId"].(string)
	reason, _ := msg["reason"].(string)
	if !strings.HasPrefix(proxyID, GuacRelayPrefix) {
		return // no log noise for close notifications from non-relay sessions
	}
	guacRelayHandleClose(proxyID, connID, reason)
}

// handleProxyError handles agent error reports such as failed dials → tears down the guacd-side
// connection so the connect fails immediately instead of hanging until timeout.
func (ac *agentConn) handleProxyError(msg map[string]any) {
	proxyID, _ := msg["proxyId"].(string)
	connID, _ := msg["connId"].(string)
	errMsg, _ := msg["error"].(string)
	if !strings.HasPrefix(proxyID, GuacRelayPrefix) {
		log.Printf("[FrameListener] proxy.error for unknown prefix: %s", proxyID)
		return
	}
	guacRelayHandleError(proxyID, connID, errMsg)
}

// handleRequest answers Request frames sent by the runtime (the runtime actively fetches data from
// the server). The current runtime's agent link (inbox/team and similar modules) only sends Notify
// frames and does not issue Requests; this handler is a protocol-defensive fallback: it replies
// to unknown Requests with an empty success:true, keeping the protocol backward compatible (the
// runtime does not parse extra fields from the response). If the runtime later depends on a
// specific Request method to fetch data, implement per-method dispatch here rather than
// removing this fallback.
func (ac *agentConn) handleRequest(header *MessageHeader, _ []byte) {
	resp := map[string]any{
		"success": true,
	}
	respBytes, _ := json.Marshal(resp)

	respHeader := MessageHeader{
		Length:   uint32(len(respBytes)),
		Sequence: header.Sequence,
		Type:     Response,
	}

	ac.mu.Lock()
	if err := ac.writeFrameLocked(&respHeader, respBytes, notifyWriteTimeout); err != nil {
		ac.conn.Close()
	}
	ac.mu.Unlock()
}

// handleHeartbeat processes heartbeat reports.
func (ac *agentConn) handleHeartbeat(msg map[string]any) {
	agentID := ac.getAgentID()
	if agentID == "" {
		return
	}

	status := "online"
	if s, ok := msg["status"].(string); ok && s != "" {
		status = s
	}

	resources := msg["resources"]
	// Link-quality statistics (reconnects/dropped/outboxPending/lastDisconnectReason/sessionUptimeMs):
	// written before UpdateStatus so they ride along in the status_changed broadcast to the Dashboard.
	if link, ok := msg["link"].(map[string]any); ok {
		ac.listener.registry.UpdateLinkHealth(agentID, link)
	}
	ac.listener.registry.UpdateStatus(agentID, status, resources)
}

// handleEvent processes agent events.
func (ac *agentConn) handleEvent(msg map[string]any) {
	event, _ := msg["event"].(string)
	data := msg["data"]

	switch event {
	case "script_output":
		if ac.listener.onScript != nil {
			dataMap, _ := data.(map[string]any)
			if dataMap == nil {
				dataMap = map[string]any{}
			}
			ac.listener.onScript(ac.getAgentID(), dataMap)
		}
		ac.listener.broadcast.BroadcastEvent("script", map[string]any{
			"event": "output",
			"data":  data,
		})
	case "trigger_fired":
		ac.listener.broadcast.BroadcastAgentEvent("trigger_fired", map[string]any{
			"agentId": ac.getAgentID(),
			"data":    data,
		})
	case "script_state":
		// Script state changes pushed by the runtime (running/paused/stopped/error), forwarded to the Dashboard.
		ac.listener.broadcast.BroadcastEvent("script", map[string]any{
			"event":   "state_changed",
			"agentId": ac.getAgentID(),
			"data":    data,
		})
	default:
		log.Printf("[FrameListener] Unknown event: %s", event)
	}
}

// sendPong sends a PONG reply.
func (ac *agentConn) sendPong() {
	ac.mu.Lock()
	defer ac.mu.Unlock()

	header := MessageHeader{
		Length: 4,
		Type:   Notify,
	}
	if err := ac.writeFrameLocked(&header, []byte("PONG"), notifyWriteTimeout); err != nil {
		ac.conn.Close()
	}
}
