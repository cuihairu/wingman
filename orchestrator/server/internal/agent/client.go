// Package agent provides the TCP frame listener and registry for runtime
// communication. The runtime (C++ agent) connects outbound to the Go server's
// FrameListener; handlers obtain agent connections via the Registry.
//
// This file holds the shared wire-protocol primitive types used by the
// listener. The legacy dialing Client/Pool (which violated the "server does
// not dial runtime" constraint) have been removed — use FrameListener + Registry.
package agent

// C++ MessageHeader struct (16 bytes, little-endian)
//
//	struct MessageHeader {
//	    uint32_t length;      // body length (4 bytes)
//	    uint32_t sequence;    // sequence number (4 bytes)
//	    MessageType type;     // message type (1 byte)
//	    uint32_t reserved;    // reserved (4 bytes) + 3 bytes padding
//	};
import "time"

const messageHeaderSize = 16
const maxResponseSize = 16 * 1024 * 1024

// notifyWriteTimeout is the upper bound for frame writes. sendNotify may run
// synchronously while TeamManager.mu is held (inbox push callback), so write
// operations must be bounded, keeping a dead connection from dragging the
// shared lock out to the TCP retransmission timeout (minutes). Tests may
// override it temporarily to shorten test cases.
var notifyWriteTimeout = 5 * time.Second

// MessageType matches the C++ MessageType enum
type MessageType uint8

const (
	Request  MessageType = 1
	Response MessageType = 2
	Notify   MessageType = 3
	Error    MessageType = 4
)

// MessageHeader is the C++-compatible message header
type MessageHeader struct {
	Length   uint32
	Sequence uint32
	Type     MessageType
	Reserved uint32
}

// Message is the message structure
type Message struct {
	Header MessageHeader
	Body   []byte
}
