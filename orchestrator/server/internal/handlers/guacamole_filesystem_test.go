package handlers

// Pass-through contract for Guacamole object streams (filesystem channel):
// the file browser (design §15 first version, SSH/SFTP tree) goes entirely
// through guacd's filesystem/get/put/body/blob instructions, and the gateway
// must forward both directions byte-for-byte verbatim — the browser only
// speaks the protocol, the gateway does not parse it (the DG-6 "one set, not
// written twice" half: once the gateway starts understanding object streams,
// the two file surfaces inevitably diverge).
//
// Uses the mock guacd's postConnect hook to exchange on the real TCP
// connection: the guacd side sends filesystem (object online) and
// body/blob/end (directory content), the browser side sends get (list/
// download request) and put (upload stream), asserting byte-for-byte equality
// in both directions. The echo semantics of ping-like internal instructions
// (empty opcode) are covered by the existing wsToGuacd comments and the uuid
// first-frame case.

import (
	"bufio"
	"net"
	"strings"
	"testing"
	"time"

	"github.com/gorilla/websocket"
)

// TestGuacGatewayObjectStreamPassesThrough verifies byte-for-byte pass-through
// of the filesystem object channel in both directions: guacd→browser
// (filesystem/body/blob/end) and browser→guacd (get/put/ack). Frame contents
// mirror the actual wire shapes of common-js requestInputStream/
// createObjectOutputStream/sendAck.
func TestGuacGatewayObjectStreamPassesThrough(t *testing.T) {
	// guacd → browser instruction sequence (shape of a real guacd SFTP
	// object: object online + directory body + one blob + end of stream)
	guacdToClient := []string{
		guacEncodeForTest("filesystem", "0", "/"),        // object 0 online, named /
		guacEncodeForTest("body", "0", "text/json", "/"), // directory body stream for get /
		guacEncodeForTest("blob", "0", "W10="),           // base64("[]"): empty directory
		guacEncodeForTest("end", "0"),                    // body stream end
	}
	// browser → guacd instruction sequence (actual common-js wire shapes)
	clientToGuacd := []string{
		guacEncodeForTest("get", "0", "/"),                                      // requestInputStream: list root directory
		guacEncodeForTest("ack", "0", "ok", "0x0"),                              // per-chunk ack for the received blob
		guacEncodeForTest("put", "0", "4", "application/octet-stream", "a.txt"), // createObjectOutputStream: upload
	}

	// mock guacd side: send filesystem → receive get → send body/blob/end →
	// receive ack → receive put → record every browser instruction byte-for-byte
	guacdSeen := make(chan string, len(clientToGuacd))
	m := startMockGuacd(t, guacRealSSHArgs)
	m.postConnect = func(conn net.Conn, rd *bufio.Reader) {
		for _, f := range guacdToClient[:1] {
			if _, err := conn.Write([]byte(f)); err != nil {
				return
			}
		}
		// Read browser instructions in order (get → ack → put); on error stop
		// (gateway already closed)
		for range clientToGuacd {
			s, err := rd.ReadString(';')
			if err != nil {
				return
			}
			guacdSeen <- strings.TrimSuffix(s, ";")
		}
		// Send the directory body sequence only after all browser instructions
		// have arrived, avoiding a race with filesystem
		for _, f := range guacdToClient[1:] {
			if _, err := conn.Write([]byte(f)); err != nil {
				return
			}
		}
		_ = conn.SetDeadline(time.Now().Add(2 * time.Second))
	}
	env := newGuacMockEnv(t, m.ln.Addr().String(), "", "", t.TempDir())
	ticket := env.requestTicket(t, `{"agentId":"guac-agent","protocol":"ssh","username":"u","password":"p"}`)

	dialer := websocket.Dialer{HandshakeTimeout: 5 * time.Second}
	wsURL := "ws" + strings.TrimPrefix(env.srv.URL, "http") + "/api/remote/guacamole?ticket=" + ticket
	ws, _, err := dialer.Dial(wsURL, nil)
	if err != nil {
		t.Fatalf("ws dial: %v", err)
	}
	defer ws.Close()

	readFrame := func() string {
		t.Helper()
		_ = ws.SetReadDeadline(time.Now().Add(5 * time.Second))
		_, data, err := ws.ReadMessage()
		if err != nil {
			t.Fatalf("read ws frame: %v", err)
		}
		return strings.TrimSuffix(string(data), ";")
	}

	// First frame is the tunnel uuid (empty-opcode internal instruction)
	if first := readFrame(); !strings.HasPrefix(first, "0.,") {
		t.Fatalf("first frame should be tunnel uuid, got %q", first)
	}

	// Browser side: after seeing the filesystem object come online, send get,
	// then ack per chunk, finally put
	wsWrite := func(frame string) {
		t.Helper()
		_ = ws.SetWriteDeadline(time.Now().Add(5 * time.Second))
		if err := ws.WriteMessage(websocket.TextMessage, []byte(frame)); err != nil {
			t.Fatalf("write ws frame: %v", err)
		}
	}
	if got := readFrame(); got != strings.TrimSuffix(guacdToClient[0], ";") {
		t.Fatalf("filesystem instruction not passed through verbatim: %q", got)
	}
	for _, f := range clientToGuacd {
		wsWrite(f)
	}

	// guacd side received get/ack/put in order, byte-for-byte identical
	for _, want := range clientToGuacd {
		select {
		case got := <-guacdSeen:
			if got != strings.TrimSuffix(want, ";") {
				t.Errorf("guacd got %q, want %q", got, strings.TrimSuffix(want, ";"))
			}
		case <-time.After(5 * time.Second):
			t.Fatalf("guacd did not receive %q", want)
		}
	}

	// Browser side received body/blob/end in order, byte-for-byte identical
	for _, want := range guacdToClient[1:] {
		if got := readFrame(); got != strings.TrimSuffix(want, ";") {
			t.Errorf("client got %q, want %q", got, strings.TrimSuffix(want, ";"))
		}
	}
}
