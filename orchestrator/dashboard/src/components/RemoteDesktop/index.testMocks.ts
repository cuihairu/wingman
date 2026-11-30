/**
 * Contents of the jest.mock factory for guacamole-common-js (jsdom has no real WS).
 *
 * Before the split there was one guac mock in index.test.tsx only; after the
 * split every test file reuses this module uniformly via:
 *   jest.mock('guacamole-common-js', () => {
 *     const m = require('./index.testMocks');
 *     return { __esModule: true, default: m.mocks, ...m.mocks };
 *   })
 * The mock shape is byte-for-byte identical to before the split (both named
 * and default exports: component source imports default, tests read the
 * named handles).
 */

// One stable display instance per Client: tests read scale calls to assert scaling
const makeDisplay = () => ({
  getElement: () => document.createElement('div'),
  getWidth: jest.fn(() => 1280),
  getHeight: jest.fn(() => 800),
  // In 1.5.0 scale is a method (this.scale = function(scale)); assignment won't work
  scale: jest.fn(),
  showCursor: jest.fn(),
  onresize: undefined as undefined | (() => void),
});
const mocks = {
  WebSocketTunnel: jest.fn().mockImplementation((url: string) => ({ url })),
  Client: jest.fn().mockImplementation(() => {
    const display = makeDisplay();
    return {
      display,
      getDisplay: () => display,
      connect: jest.fn(),
      disconnect: jest.fn(),
      sendMouseState: jest.fn(),
      sendKeyEvent: jest.fn(),
      createClipboardStream: jest.fn().mockImplementation(() => ({
        sendBlob: jest.fn(),
        sendEnd: jest.fn(),
        onack: null,
      })),
      createFileStream: jest.fn().mockImplementation((_m: string, filename: string) => ({
        sendBlob: jest.fn(),
        sendEnd: jest.fn(),
        filename,
        onack: null,
      })),
    };
  }),
  BlobWriter: jest.fn().mockImplementation((stream: unknown) => ({
    sendBlob: jest.fn(),
    oncomplete: null,
    onerror: null,
    onprogress: null,
    stream,
  })),
  Mouse: jest.fn().mockImplementation(() => ({})),
  Keyboard: jest.fn().mockImplementation(() => ({})),
  Touchscreen: jest.fn().mockImplementation(() => ({})),
  Status: { Code: { SUCCESS: 0x0000, UNSUPPORTED: 0x0100, SERVER_ERROR: 0x0200 } },
};

export default mocks;
export { mocks };
