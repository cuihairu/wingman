/**
 * ScreenshotService: subscription broadcast, unsubscribe, current frame cache,
 * listener error isolation. Driven by injecting type="screenshot" messages
 * through the WebSocketService singleton.
 */

class FakeWebSocket {
  static CONNECTING = 0;
  static OPEN = 1;
  static CLOSED = 3;
  static lastInstance: FakeWebSocket | null = null;

  readyState = FakeWebSocket.CONNECTING;
  onopen: (() => void) | null = null;
  onmessage: ((event: { data: string }) => void) | null = null;
  onclose: ((event: unknown) => void) | null = null;
  onerror: ((error: unknown) => void) | null = null;
  sent: string[] = [];
  close = jest.fn();

  constructor() {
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
}

const frame = { image: 'data:image/png;base64,QQ==', width: 640, height: 480, timestamp: 123456 };

describe('ScreenshotService', () => {
  let screenshotService: typeof import('@/services/screenshot').default;

  beforeAll(async () => {
    const wsModule = await import('@/services/websocket');
    ({ default: screenshotService } = await import('@/services/screenshot'));
    (global as any).WebSocket = FakeWebSocket;
    wsModule.default.connect();
    FakeWebSocket.lastInstance?.simulateOpen();
  });

  afterAll(() => {
    delete (global as any).WebSocket;
  });

  function pushFrame(payload: unknown = frame) {
    FakeWebSocket.lastInstance!.simulateMessage({ type: 'screenshot', data: payload });
  }

  it('caches and broadcasts on a screenshot message; subscribe immediately replays the current frame', () => {
    const listener = jest.fn();
    const unsub = screenshotService.subscribe(listener);

    pushFrame();

    expect(listener).toHaveBeenCalledWith(frame);
    expect(screenshotService.getCurrent()).toEqual(frame);

    // A new subscriber immediately receives the current frame
    const lateListener = jest.fn();
    screenshotService.subscribe(lateListener);
    expect(lateListener).toHaveBeenCalledWith(frame);

    unsub();
  });

  it('no longer receives broadcasts after unsubscribing', () => {
    const listener = jest.fn();
    const unsub = screenshotService.subscribe(listener);
    unsub();

    pushFrame({ ...frame, timestamp: 999 });

    expect(listener).toHaveBeenCalledTimes(1); // Only the replay at subscribe time
  });

  it('a message with empty data does not update the frame', () => {
    const before = screenshotService.getCurrent();
    pushFrame(null);
    expect(screenshotService.getCurrent()).toBe(before);
  });

  it('a throwing listener does not affect other listeners', () => {
    // Subscribing immediately replays the current frame (outside try/catch), so make the listener throw only from the second call onward
    let badCalls = 0;
    const bad = jest.fn(() => {
      badCalls += 1;
      if (badCalls > 1) throw new Error('listener boom');
    });
    const good = jest.fn();
    const unsubBad = screenshotService.subscribe(bad);
    const unsubGood = screenshotService.subscribe(good);
    const errorSpy = jest.spyOn(console, 'error').mockImplementation(() => {});

    pushFrame({ ...frame, timestamp: 555 });

    expect(bad).toHaveBeenCalled();
    expect(good).toHaveBeenCalledWith({ ...frame, timestamp: 555 });
    expect(errorSpy).toHaveBeenCalledWith('[Screenshot] Listener error:', expect.any(Error));

    errorSpy.mockRestore();
    unsubBad();
    unsubGood();
  });
});
