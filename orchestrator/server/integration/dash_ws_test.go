package integration

import (
	"encoding/json"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/gorilla/websocket"
)

// wsMsg mirrors the JSON structure of a Hub broadcast Message.
type wsMsg struct {
	Type  string
	Event string
	Data  map[string]any
}

// dashClient simulates a dashboard browser client: connects to /ws with a JWT and keeps receiving messages in the background.
type dashClient struct {
	t    *testing.T
	conn *websocket.Conn
	mu   sync.Mutex
	msgs []wsMsg
}

// newDashClient establishes a dashboard WebSocket connection with the given user token and waits for the welcome message.
func newDashClient(t *testing.T, httpURL, token string) *dashClient {
	t.Helper()
	wsURL := strings.Replace(httpURL, "http://", "ws://", 1) + "/ws?token=" + token
	conn, _, err := websocket.DefaultDialer.Dial(wsURL, nil)
	if err != nil {
		t.Fatalf("dashboard ws dial: %v", err)
	}
	c := &dashClient{t: t, conn: conn}
	t.Cleanup(func() { conn.Close() })
	go c.readLoop()
	c.waitFor(3*time.Second, "connected welcome message", func(m wsMsg) bool {
		return m.Type == "connected"
	})
	return c
}

func (c *dashClient) readLoop() {
	for {
		_, raw, err := c.conn.ReadMessage()
		if err != nil {
			return
		}
		var m wsMsg
		if err := json.Unmarshal(raw, &m); err != nil {
			continue
		}
		if m.Data == nil {
			m.Data = map[string]any{}
		}
		c.mu.Lock()
		c.msgs = append(c.msgs, m)
		c.mu.Unlock()
	}
}

func (c *dashClient) snapshot() []wsMsg {
	c.mu.Lock()
	defer c.mu.Unlock()
	out := make([]wsMsg, len(c.msgs))
	copy(out, c.msgs)
	return out
}

// waitFor polls accumulated history for a match (history is retained, so events earlier
// than the current moment can still be asserted).
func (c *dashClient) waitFor(timeout time.Duration, desc string, match func(wsMsg) bool) wsMsg {
	c.t.Helper()
	var result *wsMsg
	waitUntil(c.t, timeout, "waiting for WS message: "+desc, func() bool {
		msgs := c.snapshot()
		for i := range msgs {
			if match(msgs[i]) {
				result = &msgs[i]
				return true
			}
		}
		return false
	})
	if result == nil {
		c.t.Fatalf("WS message never arrived: %s", desc)
	}
	return *result
}

// waitForAgentEvent matches the type=agent&event=<event> messages produced by BroadcastAgentEvent.
func (c *dashClient) waitForAgentEvent(timeout time.Duration, event string, pred func(map[string]any) bool) wsMsg {
	return c.waitFor(timeout, "agent."+event, func(m wsMsg) bool {
		if m.Type != "agent" || m.Event != event {
			return false
		}
		return pred == nil || pred(m.Data)
	})
}

// workflowEvent matches the engine's BroadcastEvent("workflow", {event, data}) messages;
// pred receives the inner data (workflowToJSON / status / progress payloads).
func workflowEvent(event string, pred func(inner map[string]any) bool) func(wsMsg) bool {
	return func(m wsMsg) bool {
		if m.Type != "workflow" || m.Data["event"] != event {
			return false
		}
		inner, _ := m.Data["data"].(map[string]any)
		if inner == nil {
			return false
		}
		return pred == nil || pred(inner)
	}
}
