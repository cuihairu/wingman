package agent

import (
	"crypto/subtle"
	"encoding/binary"
	"fmt"
	"log"
	"net"
	"sync"
	"sync/atomic"
	"time"
	"unsafe"
)

// Broadcaster is implemented by the Hub in pkg/websocket (dependency inversion: this package
// does not import the websocket package).
type Broadcaster interface {
	BroadcastAgentEvent(eventType string, data any)
	BroadcastEvent(eventType string, data any)
}

// AgentRegistrar is implemented by Registry in the same package (the decoupling point between
// listener and registry).
type AgentRegistrar interface {
	Register(agentID, hostname, ip string, conn any)
	Unregister(agentID string)
	UpdateStatus(agentID string, status string, resources any)
	UpdateHeartbeat(agentID string)
	UpdateLinkHealth(agentID string, raw map[string]any)
	UpdatePlatform(agentID string, platform string)
	UpdateCapabilities(agentID string, caps []string)
	SetClient(agentID string, conn any)
}

// AgentConnection is the interface for sending commands to a runtime agent.
type AgentConnection interface {
	SendCommand(method string, data map[string]any) (map[string]any, error)
	SendCommandWithTimeout(method string, data map[string]any, timeout time.Duration) (map[string]any, error)
	Close()
}

// ScriptOutputHandler is called when script output is received.
type ScriptOutputHandler func(agentID string, data map[string]any)

// pendingResponse tracks an in-flight command awaiting a response.
type pendingResponse struct {
	ch chan *messageOrError
}

type messageOrError struct {
	msg map[string]any
	err error
}

// FrameListener accepts outbound TCP connections from runtimes.
type FrameListener struct {
	listener  net.Listener
	registry  AgentRegistrar
	broadcast Broadcaster
	conns     map[string]*agentConn
	mu        sync.RWMutex
	connCount uint64
	stopCh    chan struct{}
	stopOnce  sync.Once
	onScript  ScriptOutputHandler
	teamMgr   *TeamManager
	// agentTokens is the agent register token whitelist; empty = register auth disabled
	// (backward compatible). Multiple tokens may coexist for smooth rotation.
	// See docs/agent-token-auth-design.md §3.
	agentTokens []string
	// tokenStore is the per-agent token DB source (A3-P2, §6.2); nil = not enabled.
	// It coexists with the env whitelist as dual sources: a hit on either passes (evolution
	// only adds, never changes); during migration env is the fallback, and once env is
	// cleared the pure DB management-plane mode takes over.
	tokenStore *TokenStore
}

// agentConn represents a single agent TCP connection.
type agentConn struct {
	id       string
	conn     net.Conn
	agentID  string
	listener *FrameListener

	// Only readLoop reads from conn. SendCommand registers a pending
	// response keyed by sequence number; readLoop dispatches to it.
	mu      sync.Mutex // protects writes + pending map
	nextSeq uint32
	pending map[uint32]*pendingResponse

	// challengeStarted is a CAS gate: the challenge for challenge-style registration runs in
	// a separate goroutine; any further register arriving on the same connection during that
	// window is rejected (guards against concurrent double registration).
	challengeStarted atomic.Bool

	// settled is a CAS gate: whichever registration terminal state arrives first (successful
	// entry / rejected disconnect) takes effect — if the connection is closed by a concurrent
	// path during the async challenge, the challenge goroutine's later result is discarded and
	// a closed connection is never registered with the Registry.
	settled atomic.Bool
}

// NewFrameListener creates a TCP listener for runtime connections.
func NewFrameListener(registry AgentRegistrar, broadcast Broadcaster) *FrameListener {
	l := &FrameListener{
		registry:  registry,
		broadcast: broadcast,
		conns:     make(map[string]*agentConn),
		stopCh:    make(chan struct{}),
		teamMgr:   NewTeamManager(),
	}
	// Wire up real-time inbox delivery: after a TeamManager message is enqueued, this
	// callback pushes it to the online agent
	l.teamMgr.SetMessageNotifier(l.deliverInboxMessage)
	return l
}

// SetAgentTokens sets the agent register token whitelist (empty disables auth).
// Follows the SetTeamManager style: injected after construction, so existing callers and
// tests are unaffected.
func (l *FrameListener) SetAgentTokens(tokens []string) {
	l.mu.Lock()
	defer l.mu.Unlock()
	l.agentTokens = tokens
}

// authEnabled reports whether register token auth is on.
func (l *FrameListener) authEnabled() bool {
	l.mu.RLock()
	defer l.mu.RUnlock()
	return len(l.agentTokens) > 0
}

// tokenValid validates a token with constant-time comparison (defends against timing
// side-channel byte-by-byte guessing); a hit on any whitelist entry passes. It should only be
// called when authEnabled() is true (non-empty whitelist) — the call site handleRegister
// already guards this, so an empty whitelist is not handled here.
func (l *FrameListener) tokenValid(token string) bool {
	l.mu.RLock()
	tokens := l.agentTokens
	l.mu.RUnlock()
	if token == "" {
		return false
	}
	for _, t := range tokens {
		if subtle.ConstantTimeCompare([]byte(token), []byte(t)) == 1 {
			return true
		}
	}
	return false
}

// SetTokenStore sets the per-agent token DB source (nil disables DB auth).
// Same style as SetTeamManager: injected after construction, so existing callers and tests
// are unaffected.
func (l *FrameListener) SetTokenStore(store *TokenStore) {
	l.mu.Lock()
	defer l.mu.Unlock()
	l.tokenStore = store
}

// getTokenStore returns the DB token source (nil = disabled).
func (l *FrameListener) getTokenStore() *TokenStore {
	l.mu.RLock()
	defer l.mu.RUnlock()
	return l.tokenStore
}

// storeEnabled reports whether the DB token source is configured with at
// least one issued record (revoked included — revoking the last token must
// keep auth ON, fail-closed; an empty DB means the source is not in use).
func (l *FrameListener) storeEnabled() bool {
	s := l.getTokenStore()
	if s == nil {
		return false
	}
	ok, err := s.AnyExists()
	return err == nil && ok
}

// authRequired reports whether register auth is on: env whitelist or DB
// token source, either enabled (union; empty env + empty DB = closed).
func (l *FrameListener) authRequired() bool {
	return l.authEnabled() || l.storeEnabled()
}

// SetTeamManager sets the team manager (for testing/customization).
func (l *FrameListener) SetTeamManager(tm *TeamManager) {
	// Wire the notification callback outside the lock first: deliverInboxMessage acquires
	// l.mu while inside the TeamManager lock; taking the TeamManager lock here while holding
	// l.mu would create reverse-order locking (deadlock risk).
	if tm != nil {
		tm.SetMessageNotifier(l.deliverInboxMessage)
	}
	l.mu.Lock()
	defer l.mu.Unlock()
	l.teamMgr = tm
}

// GetTeamManager returns the team manager.
func (l *FrameListener) GetTeamManager() *TeamManager {
	l.mu.RLock()
	defer l.mu.RUnlock()
	return l.teamMgr
}

// determineByteOrder returns the ByteOrder used for frame encoding/decoding based on the host
// byte order (a pure function, easy to test).
func determineByteOrder(hostLittle bool) binary.ByteOrder {
	if hostLittle {
		return binary.LittleEndian
	}
	return binary.BigEndian
}

// hostIsLittleEndian detects whether the host is little-endian.
func hostIsLittleEndian() bool {
	var x uint16 = 0x0102
	return *(*byte)(unsafe.Pointer(&x)) == 0x02
}

var listenerEndian = determineByteOrder(hostIsLittleEndian())

// SetScriptOutputHandler sets the callback for script output events.
func (l *FrameListener) SetScriptOutputHandler(handler ScriptOutputHandler) {
	l.onScript = handler
}

func (l *FrameListener) getListener() net.Listener {
	l.mu.RLock()
	defer l.mu.RUnlock()
	return l.listener
}

// Start begins listening for connections.
func (l *FrameListener) Start(addr string) error {
	ln, err := net.Listen("tcp", addr)
	if err != nil {
		return err
	}
	l.mu.Lock()
	l.listener = ln
	l.mu.Unlock()
	log.Printf("[FrameListener] Listening on %s", addr)

	go l.acceptLoop()
	return nil
}

// Stop shuts down the listener and all connections.
func (l *FrameListener) Stop() {
	l.stopOnce.Do(func() {
		close(l.stopCh)
		if ln := l.getListener(); ln != nil {
			ln.Close()
		}
		l.mu.Lock()
		for id, ac := range l.conns {
			ac.conn.Close()
			delete(l.conns, id)
		}
		l.listener = nil
		l.mu.Unlock()
	})
}

// acceptLoop accepts incoming connections.
func (l *FrameListener) acceptLoop() {
	for {
		select {
		case <-l.stopCh:
			return
		default:
		}

		ln := l.getListener()
		if ln == nil {
			return
		}

		conn, err := ln.Accept()
		if err != nil {
			select {
			case <-l.stopCh:
				return
			default:
				log.Printf("[FrameListener] Accept error: %v", err)
				continue
			}
		}

		n := atomic.AddUint64(&l.connCount, 1)
		connID := fmt.Sprintf("agent_conn_%d", n)

		ac := &agentConn{
			id:       connID,
			conn:     conn,
			listener: l,
			pending:  make(map[uint32]*pendingResponse),
		}

		l.mu.Lock()
		l.conns[connID] = ac
		l.mu.Unlock()

		log.Printf("[FrameListener] New connection: %s from %s", connID, conn.RemoteAddr())
		go ac.readLoop()
	}
}

// getConnByAgent returns the currently active connection for the agentID; returns nil when
// the agent is offline. Lock order: l.mu → ac.mu (getAgentID). No ac.mu → l.mu path exists
// in the repo, so this is safe.
func (l *FrameListener) getConnByAgent(agentID string) *agentConn {
	l.mu.RLock()
	defer l.mu.RUnlock()
	for _, ac := range l.conns {
		if ac.getAgentID() == agentID {
			return ac
		}
	}
	return nil
}

// hasOtherConnForAgent reports whether any active connection other than excludeConnID is
// registered with the agentID.
func (l *FrameListener) hasOtherConnForAgent(agentID, excludeConnID string) bool {
	l.mu.RLock()
	defer l.mu.RUnlock()
	for id, ac := range l.conns {
		if id != excludeConnID && ac.getAgentID() == agentID {
			return true
		}
	}
	return false
}

// deliverInboxMessage pushes newly enqueued inbox messages to online agents in real time
// (the TeamManager notification callback). When the agent is offline nothing is pushed and
// the message stays in the in-memory buffer; readLoop cleans up the buffer on disconnect.
// The contract matches the runtime inbox module (lib/wingman/src/script/modules/inbox_module.cpp
// handleMessage/handleInboxMessage): notify type = "inbox.message",
// fields msgId / messageType / payload / timestamp.
// Note: the caller holds the TeamManager lock, so only l.mu / ac.mu may be acquired here;
// never re-enter the TeamManager's locking methods.
func (l *FrameListener) deliverInboxMessage(agentID string, msg *InboxMessage) {
	ac := l.getConnByAgent(agentID)
	if ac == nil {
		return // agent offline: keep the in-memory buffer
	}
	ac.sendNotify("inbox.message", map[string]any{
		"msgId":       msg.MsgID,
		"messageType": msg.Type,
		"payload":     msg.Payload,
		"timestamp":   msg.Timestamp.UnixMilli(),
	})
}
