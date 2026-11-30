/**
 * WebSocket URL protocol selection on an https page:
 * both constructor and connect rebuild the URL and should use wss:.
 * The jsdom page URL is pinned to https via @jest-environment-options.
 *
 * @jest-environment jsdom
 * @jest-environment-options {"url": "https://dashboard.example.com/console"}
 */

class FakeWebSocket {
  static OPEN = 1;
  static lastInstance: FakeWebSocket | null = null;

  readyState = 0;
  onopen: (() => void) | null = null;
  onmessage: ((event: { data: string }) => void) | null = null;
  onclose: ((event: { code: number; reason: string }) => void) | null = null;
  onerror: ((error: unknown) => void) | null = null;
  sent: string[] = [];
  close = jest.fn();
  url: string;

  constructor(url: string) {
    this.url = url;
    FakeWebSocket.lastInstance = this;
  }

  send(data: string) {
    this.sent.push(data);
  }
}

describe('WebSocket URLs use wss on https pages', () => {
  beforeEach(() => {
    (global as any).WebSocket = FakeWebSocket;
  });

  afterEach(() => {
    delete (global as any).WebSocket;
  });

  it('constructor and connect both rebuild URLs with wss://', async () => {
    const { WebSocketService } = await import('@/services/websocket');

    const service = new WebSocketService();
    expect(service.isConnected()).toBe(false);

    service.connect();
    expect(FakeWebSocket.lastInstance!.url).toBe('wss://dashboard.example.com/ws');

    // Reconnecting after disconnect takes the URL-rebuild branch in connect(), still wss
    service.disconnect();
    service.connect();
    expect(FakeWebSocket.lastInstance!.url).toBe('wss://dashboard.example.com/ws');
  });
});
