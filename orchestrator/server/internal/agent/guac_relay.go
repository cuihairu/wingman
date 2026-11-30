package agent

import (
	"encoding/base64"
	"fmt"
	"io"
	"log"
	"net"
	"sync"
	"sync/atomic"
)

// Guacamole target forwarding (design correction 2026-10-02, ported from cockpit
// guac_relay.go): guacd's connection to the target no longer dials the hostname directly — the
// server is often on a different network segment from the target (guacd in the cloud, the
// target on the agent's intranet), so a direct dial always fails in cloud/NAT topologies.
// Each Guacamole session starts a loopback relay listener: guacd dials the relay, the byte
// stream travels over the proxy protocol of the agent TCP link (proxy.new/proxy.data/
// proxy.close Notify frames, data is base64), and the agent dials the target from its own
// network position. The hostname semantics thus become "an address reachable from the agent
// side".
//
// The payload shape stays consistent with cockpit's proxy pipeline (proxyId/proxyType/connId/
// newConn, data base64) so both projects' agent implementations can share the protocol
// semantics (DG-6 shared infrastructure).
//
// Network topology constraint: the relay binds the server's local loopback, so guacd must be
// co-located with the server (or share loopback visibility) — the same precondition as the
// dual-mount of the recording directory path (WINGMAN_GUACD_RECORDING_PATH). See the deployment
// topology in deployments/desktop/README.md.

// GuacRelayPrefix is the proxyId prefix for Guacamole forwarding sessions. The server routes
// proxy.data/proxy.close/proxy.error by prefix (same type-naming convention as logs:/inbox.),
// keeping it out of the port-forwarding configuration surface.
const GuacRelayPrefix = "guac:"

// GuacRelaySendFunc is the server → agent Notify frame send port.
type GuacRelaySendFunc func(agentID, msgType string, data map[string]any) error

// NotifyRegistry is the registry capability needed for relay sends (*Registry satisfies it).
type NotifyRegistry interface {
	GetClient(agentID string) (AgentConn, bool)
}

// notifySender is a connection that supports pushing Notify frames (implemented by
// *agentConn; test fake connections may not implement it, in which case it fails as
// "agent does not support the proxy protocol").
type notifySender interface {
	SendNotify(msgType string, data map[string]any) error
}

// GuacRelaySendToAgent looks up the agent connection via the registry and sends a Notify
// frame. Returns an error when the agent is offline or its connection does not support Notify
// push, and the relay tears down immediately — the guacd side then sees a connect failure
// rather than hanging until timeout.
func GuacRelaySendToAgent(registry NotifyRegistry, agentID, msgType string, data map[string]any) error {
	if registry == nil {
		return fmt.Errorf("registry unavailable")
	}
	conn, ok := registry.GetClient(agentID)
	if !ok || conn == nil {
		return fmt.Errorf("agent %s not connected", agentID)
	}
	sender, ok := conn.(notifySender)
	if !ok {
		return fmt.Errorf("agent %s connection does not support notify push", agentID)
	}
	return sender.SendNotify(msgType, data)
}

// GuacRelay is the target forwarder for one Guacamole session.
type GuacRelay struct {
	agentID string
	proxyID string
	target  string // host:port from the agent-side perspective
	send    GuacRelaySendFunc

	ln net.Listener

	mu    sync.Mutex
	conns map[string]net.Conn // connID → guacd-side connection
	seq   atomic.Uint64

	closeOnce sync.Once
}

// guacRelayReg is the session-level forwarder registry (proxyID → relay). Package-level,
// following the terminal session convention; the proxy.* branch of agentConn.handleNotify
// routes by prefix to here. Tests can use the real handleNotify dispatch path (listener.go)
// to verify the return routing without a Server handle.
var (
	guacRelayRegMu sync.Mutex
	guacRelayReg   = map[string]*GuacRelay{}
)

func guacRelayLookup(proxyID string) *GuacRelay {
	guacRelayRegMu.Lock()
	defer guacRelayRegMu.Unlock()
	return guacRelayReg[proxyID]
}

// StartGuacRelay starts the relay listener. Returns the relay and "the address guacd should
// dial" (127.0.0.1:<ephemeral>, which goes into the hostname/port parameters of the connect
// instruction).
func StartGuacRelay(agentID, proxyID, target string, send GuacRelaySendFunc) (*GuacRelay, string, error) {
	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		return nil, "", fmt.Errorf("listen relay: %w", err)
	}
	r := &GuacRelay{
		agentID: agentID,
		proxyID: proxyID,
		target:  target,
		send:    send,
		ln:      ln,
		conns:   make(map[string]net.Conn),
	}
	guacRelayRegMu.Lock()
	guacRelayReg[proxyID] = r
	guacRelayRegMu.Unlock()
	go r.acceptLoop()
	return r, ln.Addr().String(), nil
}

// Close closes idempotently: the listener + all guacd-side connections (notifying the agent of
// each teardown).
func (r *GuacRelay) Close() {
	r.closeOnce.Do(func() {
		guacRelayRegMu.Lock()
		delete(guacRelayReg, r.proxyID)
		guacRelayRegMu.Unlock()
		_ = r.ln.Close()
		r.mu.Lock()
		connIDs := make([]string, 0, len(r.conns))
		for id := range r.conns {
			connIDs = append(connIDs, id)
		}
		r.mu.Unlock()
		for _, id := range connIDs {
			r.removeConn(id, "session closed")
		}
	})
}

func (r *GuacRelay) acceptLoop() {
	for {
		conn, err := r.ln.Accept()
		if err != nil {
			return // listener already closed (session ended)
		}
		go r.handleConn(conn)
	}
}

// handleConn handles one guacd dial-in: register the connection → have the agent dial the
// target → start the guacd→agent pump. Registration happens before proxy.new: by the time the
// agent's return data arrives, the connID must already be routable.
func (r *GuacRelay) handleConn(conn net.Conn) {
	connID := fmt.Sprintf("%s-%d", r.proxyID, r.seq.Add(1))
	r.mu.Lock()
	r.conns[connID] = conn
	r.mu.Unlock()

	// Raw TCP branch: the agent does not parse protocol content; the protocol endpoint is guacd
	// (true for SSH/RDP/VNC alike)
	if err := r.send(r.agentID, "proxy.new", map[string]any{
		"proxyId":   r.proxyID,
		"proxyType": "tcp",
		"target":    r.target,
		"connId":    connID,
		"newConn":   true,
	}); err != nil {
		log.Printf("Guacamole relay: proxy.new to agent %s failed: %v", r.agentID, err)
		r.removeConn(connID, "agent unavailable")
		return
	}
	r.pumpToAgent(conn, connID)
}

// pumpToAgent is the guacd → agent direction pump. Exit (EOF/error) tears down the link and
// notifies the agent. data must be copied before enqueueing/writing the frame (buf is a reused
// read buffer that the next Read overwrites before async serialization — the intermittent RDP
// crash in cockpit 0767b8b was exactly this race; keep it when porting).
func (r *GuacRelay) pumpToAgent(conn net.Conn, connID string) {
	defer r.removeConn(connID, "guacd closed")
	buf := make([]byte, 32*1024)
	for {
		n, err := conn.Read(buf)
		if n > 0 {
			payload := make([]byte, n)
			copy(payload, buf[:n])
			if err := r.send(r.agentID, "proxy.data", map[string]any{
				"proxyId": r.proxyID,
				"connId":  connID,
				"data":    base64.StdEncoding.EncodeToString(payload),
			}); err != nil {
				log.Printf("Guacamole relay: send data to agent %s failed: %v", r.agentID, err)
				return
			}
		}
		if err != nil {
			if err != io.EOF {
				log.Printf("Guacamole relay: read from guacd side %s failed: %v", connID, err)
			}
			return
		}
	}
}

// removeConn tears down one connection: closes the guacd-side socket + notifies the agent
// (idempotent — if the agent side closes first, it receives a proxy.close for a nonexistent
// connID, which is silently ignored).
func (r *GuacRelay) removeConn(connID, reason string) {
	r.mu.Lock()
	conn, ok := r.conns[connID]
	if ok {
		delete(r.conns, connID)
	}
	r.mu.Unlock()
	if !ok {
		return
	}
	log.Printf("Guacamole relay: tearing down %s (%s)", connID, reason)
	_ = conn.Close()
	_ = r.send(r.agentID, "proxy.close", map[string]any{
		"proxyId": r.proxyID,
		"connId":  connID,
		"reason":  reason,
	})
}

// guacRelayDeliver is the agent → guacd direction (routed in from handleNotify's proxy.data).
func guacRelayDeliver(proxyID, connID string, data []byte) error {
	r := guacRelayLookup(proxyID)
	if r == nil {
		return fmt.Errorf("relay %s not found", proxyID)
	}
	r.mu.Lock()
	conn, ok := r.conns[connID]
	r.mu.Unlock()
	if !ok {
		return fmt.Errorf("relay conn %s not found", connID)
	}
	_, err := conn.Write(data)
	if err != nil {
		r.removeConn(connID, "write to guacd failed")
	}
	return err
}

// guacRelayHandleClose handles an agent-side close (target disconnect/write error) → closes
// the guacd-side connection; guacd then takes the protocol-level error path toward the browser.
func guacRelayHandleClose(proxyID, connID, reason string) {
	r := guacRelayLookup(proxyID)
	if r == nil {
		return
	}
	r.removeConn(connID, "target closed: "+reason)
}

// guacRelayHandleError handles an agent dial-target failure → closes the guacd-side connection
// so guacd's connect fails immediately rather than hanging until timeout.
func guacRelayHandleError(proxyID, connID, errMsg string) {
	r := guacRelayLookup(proxyID)
	if r == nil {
		return
	}
	if connID == "" {
		// An error without connId cannot locate a connection; tear down the whole relay
		// (guacd connect will necessarily fail)
		log.Printf("Guacamole relay: agent error (no connId), closing relay %s: %s", proxyID, errMsg)
		r.Close()
		return
	}
	log.Printf("Guacamole relay: agent dial failed for %s: %s", connID, errMsg)
	r.removeConn(connID, "agent dial failed: "+errMsg)
}
