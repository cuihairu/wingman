/**
 * WebSocketService unit tests:
 * - trigger event dispatch (server broadcasts type="agent" + event="trigger_fired")
 * - server ping → client pong reply
 * - dead-heartbeat detection: proactively disconnect after more than 2 ping
 *   periods with no inbound messages, triggering a reconnect
 */

class FakeWebSocket {
  static CONNECTING = 0;
  static OPEN = 1;
  static CLOSING = 2;
  static CLOSED = 3;

  readyState = FakeWebSocket.CONNECTING;
  onopen: (() => void) | null = null;
  onmessage: ((event: { data: string }) => void) | null = null;
  onclose: ((event: { code: number; reason: string }) => void) | null = null;
  onerror: ((error: unknown) => void) | null = null;
  sent: string[] = [];
  close = jest.fn(() => {
    if (this.readyState === FakeWebSocket.CLOSED) return;
    this.readyState = FakeWebSocket.CLOSED;
    this.onclose?.({ code: 1000, reason: '' });
  });
  url: string;

  constructor(url: string) {
    this.url = url;
  }

  send(data: string) {
    this.sent.push(data);
  }

  simulateOpen() {
    this.readyState = FakeWebSocket.OPEN;
    this.onopen?.();
  }

  simulateMessage(payload: unknown) {
    this.onmessage?.({ data: JSON.stringify(payload) });
  }
}

type Fixture = {
  service: import('@/services/websocket').WebSocketService;
  socket: FakeWebSocket;
};

let WebSocketServiceClass: typeof import('@/services/websocket').WebSocketService;

describe('WebSocketService', () => {
  beforeAll(async () => {
    ({ WebSocketService } = await import('@/services/websocket'));
    WebSocketServiceClass = WebSocketService;
  });

  beforeEach(() => {
    jest.useFakeTimers();
    (global as any).WebSocket = FakeWebSocket;
  });

  afterEach(() => {
    jest.useRealTimers();
    delete (global as any).WebSocket;
  });

  function createConnected(): Fixture {
    const service = new WebSocketServiceClass();
    service.connect();
    const socket = (service as unknown as { ws: FakeWebSocket }).ws;
    expect(socket).toBeDefined();
    socket.simulateOpen();
    return { service, socket };
  }

  it('onTriggerFired dispatches the flattened runtime payload', () => {
    const { service, socket } = createConnected();
    const listener = jest.fn();

    service.onTriggerFired(listener);
    socket.simulateMessage({
      type: 'agent',
      event: 'trigger_fired',
      data: { agentId: 'agent-1', data: { id: 't1', name: 'pickup-trigger', type: 'image' } },
    });

    expect(listener).toHaveBeenCalledTimes(1);
    expect(listener).toHaveBeenCalledWith(
      expect.objectContaining({ id: 't1', name: 'pickup-trigger', type: 'image', agentId: 'agent-1' }),
    );
  });

  it('onTriggerFired ignores agent events other than trigger_fired', () => {
    const { service, socket } = createConnected();
    const listener = jest.fn();

    service.onTriggerFired(listener);
    socket.simulateMessage({ type: 'agent', event: 'connected', data: { agentId: 'a1' } });
    socket.simulateMessage({ type: 'agent', event: 'status_changed', data: { agentId: 'a1' } });

    expect(listener).not.toHaveBeenCalled();
  });

  it('onAgentConnected dispatches on type=agent + event=connected (regression guard)', () => {
    const { service, socket } = createConnected();
    const listener = jest.fn();

    service.onAgentConnected(listener);
    socket.simulateMessage({ type: 'agent', event: 'connected', data: { agentId: 'a1' } });

    expect(listener).toHaveBeenCalledWith({ agentId: 'a1' });
  });

  it('replies with pong upon receiving a server ping', () => {
    const { socket } = createConnected();

    socket.simulateMessage({ type: 'ping' });

    const pong = socket.sent.find((raw) => raw.includes('"pong"'));
    expect(pong).toBeDefined();
  });

  it('dead-heartbeat detection: no disconnect while active, proactive close after silence exceeds the threshold', () => {
    const { socket } = createConnected();

    // First 30s tick: recently active, do not disconnect
    jest.advanceTimersByTime(30000);
    expect(socket.close).not.toHaveBeenCalled();

    // Never considered dead while inbound messages keep arriving
    for (let i = 0; i < 4; i += 1) {
      socket.simulateMessage({ type: 'script', event: 'output', data: { message: 'x' } });
      jest.advanceTimersByTime(30000);
      expect(socket.close).not.toHaveBeenCalled();
    }

    // Silence crosses the 75s threshold (two 30s ping periods plus margin)
    jest.advanceTimersByTime(30000);
    jest.advanceTimersByTime(30000);
    jest.advanceTimersByTime(30000);
    expect(socket.close).toHaveBeenCalledTimes(1);
  });
});
