/**
 * WebSocketService branch coverage: token URL, duplicate connect idempotency,
 * constructor failure reconnect, disconnect/reconnect semantics, unconnected
 * send warning, wildcard listeners, both workflow message shapes, listener error
 * isolation, and exhausted reconnect budget.
 */

class FakeWebSocket {
  static CONNECTING = 0;
  static OPEN = 1;
  static CLOSING = 2;
  static CLOSED = 3;
  static lastInstance: FakeWebSocket | null = null;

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
  throwOnConstruct = false;

  constructor(url: string) {
    this.url = url;
    if (this.throwOnConstruct) {
      throw new Error('ws construct failed');
    }
    FakeWebSocket.lastInstance = this;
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

  simulateRaw(data: string) {
    this.onmessage?.({ data });
  }
}

let WebSocketService: typeof import('@/services/websocket').WebSocketService;

describe('WebSocketService branch coverage', () => {
  beforeAll(async () => {
    ({ WebSocketService } = await import('@/services/websocket'));
  });

  beforeEach(() => {
    jest.useFakeTimers();
    (global as any).WebSocket = FakeWebSocket;
    jest.spyOn(console, 'warn').mockImplementation(() => {});
    jest.spyOn(console, 'error').mockImplementation(() => {});
    jest.spyOn(console, 'log').mockImplementation(() => {});
  });

  afterEach(() => {
    jest.useRealTimers();
    jest.restoreAllMocks();
    delete (global as any).WebSocket;
  });

  it('constructor/connect builds the URL from the localStorage token (URL-encoded and appended)', () => {
    (window.localStorage.getItem as jest.Mock).mockImplementation((key: string) =>
      key === 'token' ? 'abc 123' : null,
    );
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    expect(socket.url).toContain('ws://localhost:8000/ws');
    expect(socket.url).toContain('token=abc%20123');
  });

  it('a repeated connect returns directly when the connection is already OPEN', () => {
    const service = new WebSocketService();
    service.connect();
    const first = FakeWebSocket.lastInstance!;
    first.simulateOpen();
    service.connect();
    expect(FakeWebSocket.lastInstance).toBe(first);
  });

  it('enters the reconnect queue when the WebSocket constructor throws', () => {
    (global as any).WebSocket = function () {
      throw new Error('construct failed');
    };

    const service = new WebSocketService();
    service.connect();
    expect(console.error).toHaveBeenCalledWith('[WS] Connect error:', expect.any(Error));

    (global as any).WebSocket = FakeWebSocket;
    // Retries successfully once due
    jest.advanceTimersByTime(3000);
    expect(FakeWebSocket.lastInstance).toBeInstanceOf(FakeWebSocket);
  });

  it('an unconnected send prints a warning without throwing', () => {
    const service = new WebSocketService();
    expect(() => service.send('ping', { a: 1 })).not.toThrow();
    expect(console.warn).toHaveBeenCalledWith('[WS] Cannot send message, not connected');
  });

  it('a connected send carries type/data/timestamp', () => {
    jest.spyOn(Date, 'now').mockReturnValue(12345);
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    socket.simulateOpen();
    service.send('hello', { x: 1 });

    expect(JSON.parse(socket.sent[0])).toEqual({
      type: 'hello',
      data: { x: 1 },
      timestamp: 12345,
    });
    jest.restoreAllMocks();
  });

  it('errors in wildcard listeners are also isolated', () => {
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    socket.simulateOpen();

    const bad = jest.fn(() => {
      throw new Error('wildcard boom');
    });
    const after = jest.fn();
    service.on('*', bad);
    service.on('*', after);

    socket.simulateMessage({ type: 'anything', data: {} });

    expect(after).toHaveBeenCalledTimes(1);
    expect(console.error).toHaveBeenCalledWith('[WS] Listener error:', expect.any(Error));
  });

  it('messages dispatch normally without error when there is no wildcard listener', () => {
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    socket.simulateOpen();

    const agentListener = jest.fn();
    service.on('agent', agentListener);
    // Deliberately do not register a '*' listener
    socket.simulateMessage({ type: 'agent', event: 'connected', data: { agentId: 'a' } });

    expect(agentListener).toHaveBeenCalledTimes(1);
  });

  it('the unsubscribe function returned by on() removes the listener', () => {
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    socket.simulateOpen();

    const listener = jest.fn();
    const unsub = service.on('agent', listener);
    unsub();
    socket.simulateMessage({ type: 'agent', event: 'connected', data: { agentId: 'a' } });

    expect(listener).not.toHaveBeenCalled();
  });

  it('the wildcard * listener receives all messages and listener errors are isolated', () => {
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    socket.simulateOpen();

    const bad = jest.fn(() => {
      throw new Error('listener boom');
    });
    const good = jest.fn();
    service.on('agent', bad);
    service.on('*', good);

    socket.simulateMessage({ type: 'agent', event: 'connected', data: {} });

    expect(good).toHaveBeenCalledTimes(1);
    expect(console.error).toHaveBeenCalledWith('[WS] Listener error:', expect.any(Error));
  });

  it('onConnectionState notifies and unsubscribes; listener errors are caught', () => {
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;

    const states: boolean[] = [];
    const bad = jest.fn(() => {
      throw new Error('state boom');
    });
    const unsubGood = service.onConnectionState((c) => states.push(c));
    service.onConnectionState(bad);

    socket.simulateOpen();
    expect(states).toEqual([true]);
    expect(console.error).toHaveBeenCalledWith(
      '[WS] Connection state listener error:',
      expect.any(Error),
    );

    unsubGood();
    socket.close();
    expect(states).toEqual([true]);
  });

  it('workflow events: top-level message.event shape and nested data.event shape', () => {
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    socket.simulateOpen();

    const submitted = jest.fn();
    const statusChanged = jest.fn();
    const progress = jest.fn();
    service.onWorkflowSubmitted(submitted);
    service.onWorkflowStatusChanged(statusChanged);
    service.onWorkflowProgress(progress);

    // Top-level event
    socket.simulateMessage({ type: 'workflow', event: 'submitted', data: { id: 'w1' } });
    // Nested event (data.data is the payload)
    socket.simulateMessage({
      type: 'workflow',
      data: { event: 'status_changed', data: { id: 'w1', status: 'running' } },
    });
    // Nested event (falls back to the whole data when data.data is not an object)
    socket.simulateMessage({ type: 'workflow', data: { event: 'progress' } });
    // Non-target events are not dispatched
    socket.simulateMessage({ type: 'workflow', event: 'finished', data: {} });

    expect(submitted).toHaveBeenCalledWith({ id: 'w1' });
    expect(statusChanged).toHaveBeenCalledWith({ id: 'w1', status: 'running' });
    expect(progress).toHaveBeenCalledWith({ event: 'progress' });
    expect(submitted).toHaveBeenCalledTimes(1);
  });

  it('onAgentDisconnected / onAgentStatusChanged / isConnected', () => {
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    expect(service.isConnected()).toBe(false);

    socket.simulateOpen();
    expect(service.isConnected()).toBe(true);

    const disconnected = jest.fn();
    const statusChanged = jest.fn();
    service.onAgentDisconnected(disconnected);
    service.onAgentStatusChanged(statusChanged);

    socket.simulateMessage({ type: 'agent', event: 'disconnected', data: { agentId: 'a1' } });
    socket.simulateMessage({ type: 'agent', event: 'status_changed', data: { agentId: 'a1' } });
    socket.simulateMessage({ type: 'agent', data: 'weird' });

    expect(disconnected).toHaveBeenCalledWith({ agentId: 'a1' });
    expect(statusChanged).toHaveBeenCalledWith({ agentId: 'a1' });
  });

  it('falls back to an empty object for agent events missing data', () => {
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    socket.simulateOpen();

    const disconnected = jest.fn();
    const statusChanged = jest.fn();
    const trigger = jest.fn();
    service.onAgentDisconnected(disconnected);
    service.onAgentStatusChanged(statusChanged);
    service.onTriggerFired(trigger);

    socket.simulateMessage({ type: 'agent', event: 'disconnected' });
    socket.simulateMessage({ type: 'agent', event: 'status_changed' });
    socket.simulateMessage({ type: 'agent', event: 'trigger_fired', data: { agentId: 'a9' } });

    expect(disconnected).toHaveBeenCalledWith({});
    expect(statusChanged).toHaveBeenCalledWith({});
    expect(trigger).toHaveBeenCalledWith({ agentId: 'a9' });
  });

  it('falls back to an empty object for workflow events missing data', () => {
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    socket.simulateOpen();

    const progress = jest.fn();
    service.onWorkflowProgress(progress);
    socket.simulateMessage({ type: 'workflow', event: 'progress' });

    expect(progress).toHaveBeenCalledWith({});
  });

  it('an invalid JSON message triggers a parse error log', () => {
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    socket.simulateOpen();
    socket.simulateRaw('{not json');

    expect(console.error).toHaveBeenCalledWith('[WS] Message parse error:', expect.any(Error));
  });

  it('onerror logs the error', () => {
    const service = new WebSocketService();
    service.connect();
    FakeWebSocket.lastInstance!.simulateOpen();
    FakeWebSocket.lastInstance!.onerror?.('net-fail');

    expect(console.error).toHaveBeenCalledWith('[WS] Error:', 'net-fail');
  });

  it('a manual disconnect close does not trigger automatic reconnect', () => {
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    socket.simulateOpen();

    service.disconnect();
    expect(socket.close).toHaveBeenCalled();
    expect(service.isConnected()).toBe(false);

    jest.advanceTimersByTime(60000);
    expect(FakeWebSocket.lastInstance).toBe(socket);
  });

  it('calling disconnect while reconnect is queued cancels it', () => {
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    socket.simulateOpen();

    // Trigger reconnect queuing
    socket.close();
    jest.advanceTimersByTime(1000); // Less than 3s, still queued
    service.disconnect();
    jest.advanceTimersByTime(60000);
    expect(FakeWebSocket.lastInstance).toBe(socket);
  });

  it('reconnect() can establish a connection even when none exists', () => {
    const service = new WebSocketService();
    service.reconnect();
    expect(FakeWebSocket.lastInstance).toBeInstanceOf(FakeWebSocket);
  });

  it('reconnect() ignores errors thrown by closing the old connection', () => {
    const service = new WebSocketService();
    service.connect();
    const first = FakeWebSocket.lastInstance!;
    first.simulateOpen();
    first.close.mockImplementationOnce(() => {
      throw new Error('close failed');
    });

    expect(() => service.reconnect()).not.toThrow();
    expect(FakeWebSocket.lastInstance).not.toBe(first);
  });

  it('reconnect() resets backoff and rebuilds the connection', () => {
    const service = new WebSocketService();
    service.connect();
    const first = FakeWebSocket.lastInstance!;
    first.simulateOpen();

    // Trigger one automatic reconnect queue entry
    first.close();
    jest.advanceTimersByTime(3000);
    const second = FakeWebSocket.lastInstance!;

    service.reconnect();
    expect(second.close).toHaveBeenCalled();
    // A new connection is opened after reconnect
    const third = FakeWebSocket.lastInstance!;
    expect(third).not.toBe(second);
  });

  it('auto-reconnect after abnormal close: a successful onopen resets the reconnect budget', () => {
    const service = new WebSocketService();
    service.connect();
    const first = FakeWebSocket.lastInstance!;
    first.simulateOpen();

    // Repeated abnormal closes each reconnect (onopen reset attempts, so the budget is not exhausted)
    for (let i = 0; i < 3; i += 1) {
      const before = FakeWebSocket.lastInstance!;
      before.close();
      jest.advanceTimersByTime(3000);
      expect(FakeWebSocket.lastInstance).not.toBe(before);
      FakeWebSocket.lastInstance!.simulateOpen();
    }
  });

  it('consecutive connection failures exhaust the reconnect budget and stop retries', () => {
    let constructed = 0;
    (global as any).WebSocket = class {
      constructor() {
        constructed += 1;
        throw new Error('always fails');
      }
    };

    const service = new WebSocketService();
    service.connect();
    expect(console.error).toHaveBeenCalledWith('[WS] Connect error:', expect.any(Error));

    // Exponential backoff: 3s → 6s → 12s → 24s → 48s; the budget cap is reached after the 6th attempt
    jest.advanceTimersByTime(100000);
    expect(constructed).toBe(6);
    expect(console.error).toHaveBeenCalledWith('[WS] Max reconnect attempts reached');

    // No retries after the budget is exhausted
    jest.advanceTimersByTime(600000);
    expect(constructed).toBe(6);
  });

  it('disconnect cleans up without throwing when no connection was established', () => {
    const service = new WebSocketService();
    expect(() => service.disconnect()).not.toThrow();
    expect(service.isConnected()).toBe(false);
  });

  it('onAgentConnected: non-connected events are not dispatched; connected events without data fall back to {}', () => {
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    socket.simulateOpen();

    const connected = jest.fn();
    service.onAgentConnected(connected);

    // Non-connected events do not trigger
    socket.simulateMessage({ type: 'agent', event: 'disconnected', data: { agentId: 'a1' } });
    expect(connected).not.toHaveBeenCalled();

    // A connected event without data falls back to an empty object
    socket.simulateMessage({ type: 'agent', event: 'connected' });
    expect(connected).toHaveBeenCalledTimes(1);
    expect(connected).toHaveBeenCalledWith({});
  });

  it('onTriggerFired: a message without data falls back to {} with agentId=undefined', () => {
    const service = new WebSocketService();
    service.connect();
    const socket = FakeWebSocket.lastInstance!;
    socket.simulateOpen();

    const trigger = jest.fn();
    service.onTriggerFired(trigger);

    socket.simulateMessage({ type: 'agent', event: 'trigger_fired' });

    expect(trigger).toHaveBeenCalledTimes(1);
    expect(trigger).toHaveBeenCalledWith({ agentId: undefined });
  });
});
