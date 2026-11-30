package websocket

import (
	"encoding/json"
	"fmt"
	"log"
	"net/http"
	"net/url"
	"sync"
	"time"

	"github.com/cuihaitao/wingman/orchestrator/server/internal/middleware"
	"github.com/gin-gonic/gin"
	"github.com/gorilla/websocket"
)

var upgrader = websocket.Upgrader{
	ReadBufferSize:  1024,
	WriteBufferSize: 1024,
	CheckOrigin: func(r *http.Request) bool {
		origin := r.Header.Get("Origin")
		// Non-browser clients (no Origin header) are allowed.
		if origin == "" {
			return true
		}
		// Browser connections: only allow same-host origin.
		// This prevents cross-site WebSocket hijacking.
		host := r.Host
		if host == "" {
			return false
		}
		// Origin must match the Host (with or without scheme).
		u, err := url.Parse(origin)
		if err != nil {
			return false
		}
		return u.Host == host
	},
}

// Message is a WebSocket message
type Message struct {
	Type      string `json:"type"`
	Event     string `json:"event,omitempty"`
	Data      any    `json:"data,omitempty"`
	RoomID    string `json:"roomId,omitempty"`
	Timestamp int64  `json:"timestamp,omitempty"`
}

// Connection is a WebSocket connection
type Connection struct {
	ID          string
	Conn        *websocket.Conn
	Send        chan *Message
	Hub         *Hub
	currentRoom string
	lastPing    time.Time
	mu          sync.Mutex
}

// Hub is the WebSocket connection hub
type Hub struct {
	connections map[string]*Connection
	rooms       map[string]map[string]*Connection
	register    chan *Connection
	unregister  chan *Connection
	broadcast   chan *Message
	mu          sync.RWMutex
	connCounter uint64
}

// NewHub creates a Hub
func NewHub() *Hub {
	return &Hub{
		connections: make(map[string]*Connection),
		rooms:       make(map[string]map[string]*Connection),
		register:    make(chan *Connection),
		unregister:  make(chan *Connection),
		broadcast:   make(chan *Message),
	}
}

// Run runs the Hub
func (h *Hub) Run() {
	for {
		select {
		case conn := <-h.register:
			h.mu.Lock()
			h.connections[conn.ID] = conn
			total := len(h.connections)
			h.mu.Unlock()
			log.Printf("[WS] Connected: %s (total: %d)", conn.ID, total)

		case conn := <-h.unregister:
			h.mu.Lock()
			if _, ok := h.connections[conn.ID]; ok {
				delete(h.connections, conn.ID)
				close(conn.Send)
			}
			if conn.currentRoom != "" {
				if room, ok := h.rooms[conn.currentRoom]; ok {
					delete(room, conn.ID)
					if len(room) == 0 {
						delete(h.rooms, conn.currentRoom)
					}
				}
			}
			total := len(h.connections)
			h.mu.Unlock()
			log.Printf("[WS] Disconnected: %s (total: %d)", conn.ID, total)

		case message := <-h.broadcast:
			// Collect connections under read lock to avoid holding lock during sends
			var conns []*Connection
			h.mu.RLock()
			for _, conn := range h.connections {
				conns = append(conns, conn)
			}
			h.mu.RUnlock()

			var stale []string
			for _, conn := range conns {
				select {
				case conn.Send <- message:
				default:
					stale = append(stale, conn.ID)
				}
			}

			if len(stale) > 0 {
				h.mu.Lock()
				for _, id := range stale {
					if conn, ok := h.connections[id]; ok {
						close(conn.Send)
						delete(h.connections, id)

						// Also remove from rooms if present
						if conn.currentRoom != "" {
							if room, ok := h.rooms[conn.currentRoom]; ok {
								delete(room, id)
								if len(room) == 0 {
									delete(h.rooms, conn.currentRoom)
								}
							}
						}
					}
				}
				h.mu.Unlock()
			}
		}
	}
}

// JoinRoom joins a room
func (h *Hub) JoinRoom(connID, roomID string) {
	h.mu.Lock()
	defer h.mu.Unlock()

	conn, ok := h.connections[connID]
	if !ok {
		return
	}

	if conn.currentRoom != "" {
		if oldRoom, ok := h.rooms[conn.currentRoom]; ok {
			delete(oldRoom, connID)
		}
	}

	if _, ok := h.rooms[roomID]; !ok {
		h.rooms[roomID] = make(map[string]*Connection)
	}
	h.rooms[roomID][connID] = conn
	conn.currentRoom = roomID
}

// LeaveRoom leaves the current room
func (h *Hub) LeaveRoom(connID string) {
	h.mu.Lock()
	defer h.mu.Unlock()

	conn, ok := h.connections[connID]
	if !ok || conn.currentRoom == "" {
		return
	}

	if room, ok := h.rooms[conn.currentRoom]; ok {
		delete(room, connID)
		if len(room) == 0 {
			delete(h.rooms, conn.currentRoom)
		}
	}

	conn.currentRoom = ""
}

// BroadcastToRoom broadcasts to a room
func (h *Hub) BroadcastToRoom(roomID string, message *Message) {
	h.mu.RLock()
	defer h.mu.RUnlock()

	room, ok := h.rooms[roomID]
	if !ok {
		return
	}

	for _, conn := range room {
		select {
		case conn.Send <- message:
		default:
		}
	}
}

// BroadcastEvent broadcasts an event
func (h *Hub) BroadcastEvent(eventType string, data any) {
	message := &Message{
		Type:      eventType,
		Data:      data,
		Timestamp: time.Now().Unix(),
	}
	h.broadcast <- message
}

// BroadcastDebugEvent broadcasts a debug event
func (h *Hub) BroadcastDebugEvent(eventType string, data any) {
	message := &Message{
		Type:      "debugger",
		Event:     eventType,
		Data:      data,
		Timestamp: time.Now().Unix(),
	}
	h.broadcast <- message
}

// BroadcastAgentEvent broadcasts an agent event
func (h *Hub) BroadcastAgentEvent(eventType string, data any) {
	message := &Message{
		Type:      "agent",
		Event:     eventType,
		Data:      data,
		Timestamp: time.Now().Unix(),
	}
	h.broadcast <- message
}

// ConnectionCount returns the number of currently active WebSocket connections (sampled by the metrics endpoint).
func (h *Hub) ConnectionCount() int {
	h.mu.RLock()
	defer h.mu.RUnlock()
	return len(h.connections)
}

// HandleWebSocket handles a WebSocket connection
func HandleWebSocket(c *gin.Context, hub *Hub) {
	token := c.Query("token")
	if token == "" {
		token = middleware.ParseBearerToken(c.GetHeader("Authorization"))
	}
	if token == "" {
		c.JSON(http.StatusUnauthorized, gin.H{"success": false, "error": "authorization required"})
		return
	}
	if _, err := middleware.ValidateTokenString(token); err != nil {
		c.JSON(http.StatusUnauthorized, gin.H{"success": false, "error": "invalid token"})
		return
	}

	conn, err := upgrader.Upgrade(c.Writer, c.Request, nil)
	if err != nil {
		log.Printf("[WS] Upgrade error: %v", err)
		return
	}
	hub.mu.Lock()
	hub.connCounter++
	connID := fmt.Sprintf("ws_%d", hub.connCounter)
	hub.mu.Unlock()

	wsConn := &Connection{
		ID:       connID,
		Conn:     conn,
		Send:     make(chan *Message, 256),
		Hub:      hub,
		lastPing: time.Now(),
	}

	hub.register <- wsConn

	// Send the welcome message
	welcome := &Message{
		Type:      "connected",
		Data:      gin.H{"connectionId": connID},
		Timestamp: time.Now().Unix(),
	}
	wsConn.Send <- welcome

	// Start the read and write goroutines
	go wsConn.writePump()
	go wsConn.readPump()
}

// readPump reads incoming messages
func (c *Connection) readPump() {
	defer func() {
		c.Hub.unregister <- c
		c.Conn.Close()
	}()

	c.Conn.SetReadDeadline(time.Now().Add(60 * time.Second))
	c.Conn.SetPongHandler(func(string) error {
		c.Conn.SetReadDeadline(time.Now().Add(60 * time.Second))
		c.mu.Lock()
		c.lastPing = time.Now()
		c.mu.Unlock()
		return nil
	})

	for {
		_, message, err := c.Conn.ReadMessage()
		if err != nil {
			if websocket.IsUnexpectedCloseError(err, websocket.CloseGoingAway, websocket.CloseAbnormalClosure) {
				log.Printf("[WS] Read error: %v", err)
			}
			break
		}

		var msg Message
		if err := json.Unmarshal(message, &msg); err != nil {
			log.Printf("[WS] JSON error: %v", err)
			continue
		}

		switch msg.Type {
		case "pong":
			c.mu.Lock()
			c.lastPing = time.Now()
			c.mu.Unlock()
		case "join_room":
			c.Hub.JoinRoom(c.ID, msg.RoomID)
		case "leave_room":
			c.Hub.LeaveRoom(c.ID)
		case "room_message":
			c.Hub.BroadcastToRoom(msg.RoomID, &Message{
				Type:      "room",
				Event:     "message",
				RoomID:    msg.RoomID,
				Data:      msg.Data,
				Timestamp: time.Now().Unix(),
			})
		}
	}
}

// pingInterval controls how often writePump sends WebSocket pings.
// Kept as a variable so tests can shorten it.
var pingInterval = 30 * time.Second

// writePump writes outgoing messages
func (c *Connection) writePump() {
	ticker := time.NewTicker(pingInterval)
	defer func() {
		ticker.Stop()
		c.Conn.Close()
	}()

	for {
		select {
		case message, ok := <-c.Send:
			c.Conn.SetWriteDeadline(time.Now().Add(10 * time.Second))
			if !ok {
				c.Conn.WriteMessage(websocket.CloseMessage, []byte{})
				return
			}

			data, err := json.Marshal(message)
			if err != nil {
				log.Printf("[WS] Marshal error: %v", err)
				continue
			}

			if err := c.Conn.WriteMessage(websocket.TextMessage, data); err != nil {
				return
			}

		case <-ticker.C:
			c.Conn.SetWriteDeadline(time.Now().Add(10 * time.Second))
			if err := c.Conn.WriteMessage(websocket.PingMessage, nil); err != nil {
				return
			}
		}
	}
}
