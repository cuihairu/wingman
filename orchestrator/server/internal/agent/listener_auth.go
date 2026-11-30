package agent

import (
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/hex"
	"fmt"
	"log"
	"time"
)

// handleRegister processes agent registration.
func (ac *agentConn) handleRegister(msg map[string]any) {
	agentID, _ := msg["agentId"].(string)
	hostname, _ := msg["hostname"].(string)
	// Platform identifier (android/desktop/...): older desktop agents do not report it, so
	// the default is normalized to desktop by the Registry. See docs/android-agent-design.md §3.3.
	platform, _ := msg["platform"].(string)

	// Capabilities (reported via agent.register, ADR: Capability System): parsed leniently;
	// missing or wrongly typed fields are treated as an empty set and do not reject registration;
	// unknown entries outside the vocabulary are stored as usual (see unknownCapabilities in
	// registry.ToJSON).
	capList := []string{}
	if rawCaps, ok := msg["capabilities"].([]any); ok {
		for _, rc := range rawCaps {
			if s, ok := rc.(string); ok && s != "" {
				capList = append(capList, s)
			}
		}
	}

	// Register authentication (docs/agent-token-auth-design.md §2/§6) has three paths:
	// ① challenge-response (register carries challenge:true, no plaintext token,
	//    §6.1): send auth.challenge{nonce}; the agent replies with HMAC-SHA256
	//    (key = sha256hex(token), the same value as the DB hash column, so the server does not
	//    need to hold the plaintext). The challenge runs in a separate goroutine —
	//    handleRegister is driven by readLoop, so waiting synchronously for the Response would
	//    deadlock itself.
	// ② plaintext token at the top level (env whitelist ∪ DB hash, P1/P2.2; a hit on either
	//    source passes).
	// ③ disabled (empty env + no DB record, backward compatible).
	// The failure path is unified: ack success:false then disconnect immediately — no agentID
	// is set, nothing enters the Registry; an unauthorized connection may not remain on the
	// link (an empty agentID naturally skips Unregister when readLoop exits).
	if ac.listener.authRequired() {
		if challenge, _ := msg["challenge"].(bool); challenge {
			if !ac.challengeStarted.CompareAndSwap(false, true) {
				ac.rejectRegister(agentID)
				return
			}
			go func() {
				if ac.verifyChallengeHMAC(agentID) {
					ac.completeRegistration(agentID, hostname, platform, capList)
				} else {
					ac.rejectRegister(agentID)
				}
			}()
			return
		}
		token, _ := msg["token"].(string)
		envOK := ac.listener.tokenValid(token)
		storeOK := false
		if store := ac.listener.getTokenStore(); store != nil {
			_, storeOK = store.Verify(token, agentID)
		}
		if !envOK && !storeOK {
			ac.rejectRegister(agentID)
			return
		}
	}

	ac.completeRegistration(agentID, hostname, platform, capList)
}

// completeRegistration commits to the Registry and sends the successful registration ack
// (shared final step for the async challenge path and the synchronous path). The settled CAS
// guarantees the registration terminal state takes effect only once.
func (ac *agentConn) completeRegistration(agentID, hostname, platform string, capList []string) {
	if !ac.settled.CompareAndSwap(false, true) {
		return
	}
	if agentID == "" {
		agentID = fmt.Sprintf("agent_%s", ac.conn.RemoteAddr().String())
	}

	ac.setAgentID(agentID)
	ac.listener.registry.Register(agentID, hostname, ac.conn.RemoteAddr().String(), ac)
	ac.listener.registry.UpdatePlatform(agentID, platform)
	ac.listener.registry.UpdateCapabilities(agentID, capList)
	ac.listener.registry.SetClient(agentID, ac)

	ac.sendNotify("agent.register_ack", map[string]any{
		"success": true,
		"agentId": agentID,
	})

	log.Printf("[FrameListener] Agent registered: %s (%s)", agentID, hostname)
}

// rejectRegister is the unified registration rejection path: ack success:false + disconnect +
// log.
func (ac *agentConn) rejectRegister(agentID string) {
	if !ac.settled.CompareAndSwap(false, true) {
		return
	}
	ac.sendNotify("agent.register_ack", map[string]any{
		"success": false,
		"agentId": agentID,
		"error":   "invalid or missing token",
	})
	log.Printf("[Auth] register rejected from %s (agentId=%q)",
		ac.conn.RemoteAddr(), agentID)
	ac.conn.Close()
}

// challengeTimeout is the timeout for waiting on an auth.challenge reply; a var so tests can
// shorten it.
var challengeTimeout = 5 * time.Second

// verifyChallengeHMAC validates the challenge-response (§6.1): send a 32-byte nonce and wait
// for the agent's HMAC-SHA256(key, nonce) (key = sha256hex(token), derived on the agent side
// so the plaintext never crosses the network; on the server env tokens are derived from
// plaintext while the DB uses the hash column directly).
func (ac *agentConn) verifyChallengeHMAC(agentID string) bool {
	raw := make([]byte, 32)
	if _, err := rand.Read(raw); err != nil {
		log.Printf("[Auth] challenge nonce generation failed: %v", err)
		return false
	}
	nonceHex := hex.EncodeToString(raw)

	resp, err := ac.SendCommandWithTimeout("auth.challenge",
		map[string]any{"nonce": nonceHex}, challengeTimeout)
	if err != nil {
		log.Printf("[Auth] challenge failed from %s (agentId=%q): %v",
			ac.conn.RemoteAddr(), agentID, err)
		return false
	}
	macHex, _ := resp["hmac"].(string)
	if ac.listener.hmacMatchesEnv(macHex, nonceHex) {
		return true
	}
	if store := ac.listener.getTokenStore(); store != nil {
		if _, ok := store.VerifyHMAC(macHex, nonceHex, agentID); ok {
			return true
		}
	}
	return false
}

// tokenMAC uses keyHex (the token's sha256 hex or the DB hash column) as the HMAC-SHA256 key
// and nonceHex as the message, returning the lowercase hex MAC.
func tokenMAC(keyHex, nonceHex string) string {
	h := hmac.New(sha256.New, []byte(keyHex))
	h.Write([]byte(nonceHex))
	return hex.EncodeToString(h.Sum(nil))
}

// sha256Hex returns the lowercase hex sha256 of s.
func sha256Hex(s string) string {
	sum := sha256.Sum256([]byte(s))
	return hex.EncodeToString(sum[:])
}

// hmacMatchesEnv validates the challenge reply against the env whitelist (plaintext-derived
// keys).
func (l *FrameListener) hmacMatchesEnv(macHex, nonceHex string) bool {
	if macHex == "" {
		return false
	}
	l.mu.RLock()
	tokens := l.agentTokens
	l.mu.RUnlock()
	for _, t := range tokens {
		if subtle.ConstantTimeCompare([]byte(macHex), []byte(tokenMAC(sha256Hex(t), nonceHex))) == 1 {
			return true
		}
	}
	return false
}
