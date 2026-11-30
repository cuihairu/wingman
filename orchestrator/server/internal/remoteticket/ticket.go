// Package remoteticket provides one-time, short-lived connection tickets for remote desktop
// (Guacamole pixel surface).
//
// Design follows the docs/remote-gateway-guacamole-design.md §8 security model:
//   - Tickets are valid for 5 minutes and consumed by ValidateTicket itself (one-time),
//     so the leak window is bounded;
//   - Connection parameters (protocol/host/port/credentials) travel with the ticket; credentials
//     exist only in the server → guacd connect command and are never sent to the browser;
//   - The WS handshake is the sole consumption point of a ticket; reconnects after a dropped
//     connection must request a new one (consistent with terminal/desktop reconnect behavior).
package remoteticket

import (
	"crypto/rand"
	"encoding/hex"
	"errors"
	"sync"
	"time"
)

// TTL ticket validity period. Under one-time semantics this is only an upper bound on the leak window.
const TTL = 5 * time.Minute

// Common errors (testable with errors.Is).
var (
	ErrNotFound = errors.New("remoteticket: ticket not found")
	ErrExpired  = errors.New("remoteticket: ticket expired")
	ErrConsumed = errors.New("remoteticket: ticket already consumed")
)

// Ticket handshake credential for one remote desktop connection.
type Ticket struct {
	ID        string
	UserID    uint
	Username  string
	Params    map[string]string
	ExpiresAt time.Time
	Consumed  bool
}

// Manager ticket manager. Zero dependencies (no DB/network), easy to unit test;
// a background sweeper goroutine prevents expired tickets accumulating over long runs.
type Manager struct {
	mu            sync.Mutex
	tickets       map[string]*Ticket
	sweepInterval time.Duration
	stopCh        chan struct{}
	stopOnce      sync.Once
}

// NewManager creates the manager and starts expiry sweeping (stopped by Stop; tests can pass a short interval).
func NewManager() *Manager {
	return newManagerWithSweep(TTL)
}

func newManagerWithSweep(interval time.Duration) *Manager {
	m := &Manager{
		tickets:       make(map[string]*Ticket),
		sweepInterval: interval,
		stopCh:        make(chan struct{}),
	}
	go m.sweepLoop()
	return m
}

// Stop stops the background sweeper. Idempotent.
func (m *Manager) Stop() {
	m.stopOnce.Do(func() { close(m.stopCh) })
}

// GenerateTicket issues a new ticket. params carries connection parameters (protocol/host/port/
// username/password/width/height/readOnly, etc.) validated by the caller (the ticket REST
// handler); the Manager only transports them transparently.
func (m *Manager) GenerateTicket(userID uint, username string, params map[string]string) (*Ticket, error) {
	buf := make([]byte, 16)
	if _, err := rand.Read(buf); err != nil {
		return nil, err
	}
	t := &Ticket{
		ID:        hex.EncodeToString(buf),
		UserID:    userID,
		Username:  username,
		Params:    params,
		ExpiresAt: time.Now().Add(TTL),
	}
	m.mu.Lock()
	m.tickets[t.ID] = t
	m.mu.Unlock()
	return t, nil
}

// ValidateTicket validates and consumes a ticket (one-time). Returns nil and a specific error when conditions are not met.
func (m *Manager) ValidateTicket(id string) (*Ticket, error) {
	m.mu.Lock()
	defer m.mu.Unlock()
	t, ok := m.tickets[id]
	if !ok {
		return nil, ErrNotFound
	}
	// One-time semantics: consume first, then judge, regardless of subsequent expiry.
	m.deleteLocked(id)
	if time.Now().After(t.ExpiresAt) {
		return nil, ErrExpired
	}
	t.Consumed = true
	return t, nil
}

func (m *Manager) deleteLocked(id string) {
	delete(m.tickets, id)
}

func (m *Manager) sweepLoop() {
	ticker := time.NewTicker(m.sweepInterval)
	defer ticker.Stop()
	for {
		select {
		case <-m.stopCh:
			return
		case <-ticker.C:
			m.sweepOnce()
		}
	}
}

func (m *Manager) sweepOnce() {
	now := time.Now()
	m.mu.Lock()
	defer m.mu.Unlock()
	for id, t := range m.tickets {
		if now.After(t.ExpiresAt) {
			delete(m.tickets, id)
		}
	}
}
