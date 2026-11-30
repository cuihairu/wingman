/**
 * Remote desktop modal tests: opening requests a ticket and establishes the tunnel,
 * view-only mode does not mount keyboard injection, closing cleans up the session;
 * phase two: clipboard send/receive (per-chunk ack), file upload/download, record
 * ticket and recording indicator, VNC without file UI.
 * guacamole-common-js is fully mocked (jsdom has no real WS).
 */
import { fireEvent, render, waitFor } from '@testing-library/react';
import React from 'react';
import { message } from 'antd';
import { BlobWriter, Client, Keyboard, Mouse, WebSocketTunnel } from 'guacamole-common-js';
import RemoteDesktopModal, { guacDecodeBase64, guacEncodeBase64 } from './index';
import { createRemoteTicket, reportRemoteFileOp } from '@/services/remote';
import { RTL_ASYNC_UTIL_TIMEOUT } from '@/testSupport/rtlWindow';

jest.mock('@/services/remote', () => ({
  createRemoteTicket: jest.fn(),
  reportRemoteFileOp: jest.fn(),
  guacamoleWSPath: jest.fn(() => 'ws://localhost/api/remote/guacamole'),
}));

jest.mock('guacamole-common-js', () => {
  const displayElement = () => {
    const el = document.createElement('div');
    return el;
  };
  const mockDisplay = () => ({
    getElement: displayElement,
    getWidth: jest.fn(() => 1280),
    getHeight: jest.fn(() => 800),
    scale: 1,
    showCursor: jest.fn(),
  });
  const mocks = {
    WebSocketTunnel: jest.fn().mockImplementation((url: string) => ({ url })),
    Client: jest.fn().mockImplementation(() => ({
      getDisplay: mockDisplay,
      connect: jest.fn(),
      disconnect: jest.fn(),
      sendMouseState: jest.fn(),
      sendKeyEvent: jest.fn(),
      sendSize: jest.fn(),
      sendAck: jest.fn(),
      createClipboardStream: jest.fn().mockImplementation(() => ({
        sendBlob: jest.fn(),
        sendEnd: jest.fn(),
        onack: null,
      })),
      createFileStream: jest.fn().mockImplementation((_mimetype: string, filename: string) => ({
        sendBlob: jest.fn(),
        sendEnd: jest.fn(),
        filename,
        onack: null,
      })),
    })),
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
  // The real package is UMD (constructors hang off default); the component uses
  // default and test assertions use the named exports -- both paths share one reference.
  return { __esModule: true, default: mocks, ...mocks };
});

const mockedCreate = createRemoteTicket as jest.MockedFunction<typeof createRemoteTicket>;
const mockedReport = reportRemoteFileOp as jest.MockedFunction<typeof reportRemoteFileOp>;
const MockedClient = Client as jest.Mock;
const MockedKeyboard = Keyboard as jest.Mock;
const MockedBlobWriter = BlobWriter as jest.Mock;

/**
 * Relaxed waitFor: the default 1000 ms is occasionally too short when the CPU is
 * saturated (full-repo parallel CI), making the "issue ticket -> create client ->
 * setState" async chain fail spuriously. Use the shared adaptive window (scales with
 * CPU oversubscription, 5 s when idle, see @/testSupport/rtlWindow). Only the wait
 * window is relaxed; no assertion is weakened.
 */
const WAIT_TIMEOUT = RTL_ASYNC_UTIL_TIMEOUT;
const waitForUI: typeof waitFor = (callback, options) =>
  waitFor(callback, { timeout: WAIT_TIMEOUT, ...options });

function renderModal(
  open: boolean,
  props: Partial<React.ComponentProps<typeof RemoteDesktopModal>> = {},
) {
  const onCancel = jest.fn();
  const utils = render(
    <RemoteDesktopModal
      open={open}
      onCancel={onCancel}
      agentId="agent-1"
      protocol="rdp"
      username="ubuntu"
      password="pw"
      {...props}
    />,
  );
  return { ...utils, onCancel };
}

/** Most recently created mocked client instance */
function lastClient() {
  return MockedClient.mock.results[MockedClient.mock.results.length - 1].value;
}

/** Fake InputStream: captures the onblob/onend handlers registered by the component for chunk-by-chunk feeding */
function fakeInputStream() {
  let blobHandler: (data: string) => void = () => {};
  let endHandler: () => void = () => {};
  const stream = {
    sendAck: jest.fn(),
    set onblob(fn: (data: string) => void) {
      blobHandler = fn;
    },
    get onblob(): (data: string) => void {
      return blobHandler;
    },
    set onend(fn: () => void) {
      endHandler = fn;
    },
    get onend(): () => void {
      return endHandler;
    },
  };
  return { stream, emitBlob: (d: string) => blobHandler(d), emitEnd: () => endHandler() };
}

describe('RemoteDesktopModal', () => {
  beforeEach(() => {
    jest.clearAllMocks();
    mockedCreate.mockResolvedValue({ ticket: 'tk-9', expiresAt: '2026-09-23T12:00:00Z' });
    // handleAudit attaches .catch to the return value: must return a Promise
    mockedReport.mockResolvedValue(undefined);
  });

  it('requests a ticket and opens the WS tunnel + connect on open', async () => {
    const { unmount } = renderModal(true);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    expect(mockedCreate).toHaveBeenCalledWith(
      expect.objectContaining({ agentId: 'agent-1', protocol: 'rdp', readOnly: false }),
    );
    expect(WebSocketTunnel).toHaveBeenCalledWith('ws://localhost/api/remote/guacamole');
    const instance = lastClient();
    expect(instance.connect).toHaveBeenCalledWith('ticket=tk-9');
    unmount();
  });

  it('mounts keyboard injection in control mode but not in view-only mode', async () => {
    const { unmount } = renderModal(true);
    await waitForUI(() => expect(Keyboard).toHaveBeenCalled());
    unmount();

    mockedCreate.mockResolvedValue({ ticket: 'tk-ro', expiresAt: 'x' });
    const { unmount: unmount2 } = renderModal(true, { readOnly: true });
    await waitForUI(() => expect(MockedClient).toHaveBeenCalledTimes(2));
    expect(Keyboard).toHaveBeenCalledTimes(1); // No new keyboard in view-only mode
    unmount2();
  });

  it('disconnects on close', async () => {
    const { rerender } = renderModal(true);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    const instance = lastClient();
    rerender(
      <RemoteDesktopModal open={false} onCancel={jest.fn()} agentId="agent-1" protocol="rdp" />,
    );
    await waitForUI(() => expect(instance.disconnect).toHaveBeenCalled());
  });

  it('shows an error when ticket issuance fails', async () => {
    mockedCreate.mockRejectedValueOnce(
      new Error('desktop:control permission required for control mode'),
    );
    const { findByText } = renderModal(true, { protocol: 'vnc' });
    expect(await findByText(/desktop:control permission required/)).toBeTruthy();
  });

  // ---------- Phase two: recording (§16) ----------

  it('passes the record flag to the ticket and shows the recording indicator', async () => {
    const { findByText, unmount } = renderModal(true, { record: true });
    expect(await findByText(/会话录制中/)).toBeTruthy(); // i18n-keep: rendered label from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    expect(mockedCreate).toHaveBeenCalledWith(expect.objectContaining({ record: true }));
    unmount();
  });

  it('does not record by default: no record flag on the ticket and no indicator', async () => {
    const { queryByText, unmount } = renderModal(true);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    expect(mockedCreate).toHaveBeenCalledWith(expect.objectContaining({ record: false }));
    expect(queryByText(/会话录制中/)).toBeNull(); // i18n-keep: rendered label from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    unmount();
  });

  // ---------- Phase two: clipboard (§14) ----------

  it('onclipboard with text: per-chunk ack + display + copy button', async () => {
    const { findByText, unmount } = renderModal(true);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    const client = lastClient();

    const { stream, emitBlob, emitEnd } = fakeInputStream();
    client.onclipboard(stream, 'text/plain');
    emitBlob(guacEncodeBase64('远端复')); // i18n-keep: clipboard test payload split across chunks
    emitBlob(guacEncodeBase64('制内容')); // i18n-keep
    emitEnd();

    expect(await findByText(/远端复制内容/)).toBeTruthy(); // i18n-keep: rendered text from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    expect(stream.sendAck).toHaveBeenCalledTimes(2);
    expect(stream.sendAck).toHaveBeenCalledWith('ok', 0x0000);
    expect(await findByText(/复制到本地/)).toBeTruthy(); // i18n-keep: rendered button from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    unmount();
  });

  it('rejects a non-text/* clipboard stream with an UNSUPPORTED ack', async () => {
    const { unmount } = renderModal(true);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    const client = lastClient();

    const sendAck = jest.fn();
    client.onclipboard({ sendAck }, 'image/png');
    expect(sendAck).toHaveBeenCalledWith('unsupported', 0x0100);
    unmount();
  });

  it('sends clipboard text in control mode: createClipboardStream + base64 + sendEnd', async () => {
    const { findByPlaceholderText, findByText, unmount } = renderModal(true);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    const client = lastClient();

    const input = await findByPlaceholderText('输入文本发送到远端剪贴板'); // i18n-keep: placeholder from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    fireEvent.change(input, { target: { value: '本地复制内容' } }); // i18n-keep: clipboard test payload
    // antd automatically inserts a space in the two-character Chinese button label // i18n-keep
    fireEvent.click(await findByText(/^发\s?送$/)); // i18n-keep: rendered button from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx

    expect(client.createClipboardStream).toHaveBeenCalledWith('text/plain');
    const stream = client.createClipboardStream.mock.results[0].value;
    expect(stream.sendBlob).toHaveBeenCalledWith(guacEncodeBase64('本地复制内容')); // i18n-keep
    expect(stream.sendEnd).toHaveBeenCalled();
    unmount();
  });

  it('hides the clipboard send UI in view-only mode', async () => {
    const { queryByPlaceholderText, unmount } = renderModal(true, { readOnly: true });
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    expect(queryByPlaceholderText('输入文本发送到远端剪贴板')).toBeNull(); // i18n-keep: placeholder from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    unmount();
  });

  // ---------- Phase two: file transfer (§15) ----------

  it('shows the upload UI for ssh; upload uses createFileStream + BlobWriter + sendEnd on completion', async () => {
    const messageSpy = jest.spyOn(message, 'success').mockImplementation(() => ({}) as never);
    const { container, unmount } = renderModal(true, { protocol: 'ssh' });
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    const client = lastClient();

    // Modal content renders into a body portal; query via document.body
    const fileInput = document.body.querySelector('input[type="file"]') as HTMLInputElement;
    expect(fileInput).toBeTruthy();

    const file = new File(['file-bytes'], 'report.txt', { type: 'text/plain' });
    fireEvent.change(fileInput, { target: { files: [file] } });

    expect(client.createFileStream).toHaveBeenCalledWith('text/plain', 'report.txt');
    const stream = client.createFileStream.mock.results[0].value;
    expect(MockedBlobWriter).toHaveBeenCalledWith(stream);
    const writer = MockedBlobWriter.mock.results[0].value;
    expect(writer.sendBlob).toHaveBeenCalledWith(file);

    // Completion callback: sendEnd first, then notify (message is globally mounted; asserted via spy)
    writer.oncomplete();
    expect(stream.sendEnd).toHaveBeenCalled();
    await waitForUI(() => expect(messageSpy).toHaveBeenCalledWith('report.txt 上传完成')); // i18n-keep: notification from src/components/RemoteDesktop/useGuacamoleSession.ts
    messageSpy.mockRestore();
    unmount();
  });

  it('does not render any file transfer UI for vnc (no file channel)', async () => {
    const { queryByText, unmount } = renderModal(true, { protocol: 'vnc' });
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    expect(document.body.querySelector('input[type="file"]')).toBeNull();
    expect(queryByText(/上传文件/)).toBeNull(); // i18n-keep: rendered button from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    unmount();
  });

  it('disables the upload button in view-only mode (SSH)', async () => {
    const { findByText, unmount } = renderModal(true, { protocol: 'ssh', readOnly: true });
    const btn = (await findByText(/上传文件/)).closest('button'); // i18n-keep: rendered button from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    expect(btn).toBeTruthy();
    expect(btn!.disabled).toBe(true);
    unmount();
  });

  it('onfile aggregates chunks and triggers a browser download', async () => {
    // jsdom does not implement createObjectURL: stub it manually to record the download name
    const urlMock = { createObjectURL: jest.fn(() => 'blob:mock'), revokeObjectURL: jest.fn() };
    Object.assign(URL, urlMock);
    const clicks: string[] = [];
    const origCreate = document.createElement.bind(document);
    const createSpy = jest.spyOn(document, 'createElement').mockImplementation((tag: string) => {
      if (tag === 'a') {
        const a = origCreate('a');
        Object.defineProperty(a, 'click', { value: () => clicks.push(a.download) });
        return a;
      }
      return origCreate(tag);
    });

    try {
      const { unmount } = renderModal(true);
      await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
      const client = lastClient();

      const { stream, emitBlob, emitEnd } = fakeInputStream();
      client.onfile(stream, 'remote-dump.txt', 'text/plain');
      emitBlob(btoa('part-1'));
      emitBlob(btoa('part-2'));
      emitEnd();

      expect(stream.sendAck).toHaveBeenCalledTimes(2);
      expect(urlMock.createObjectURL).toHaveBeenCalled();
      expect(clicks).toContain('remote-dump.txt');
      expect(urlMock.revokeObjectURL).toHaveBeenCalledWith('blob:mock');
      unmount();
    } finally {
      createSpy.mockRestore();
    }
  });

  // ---------- base64 helpers (stream payload encoding) ----------

  it('guacEncodeBase64/guacDecodeBase64 round-trips Chinese text losslessly', () => {
    const text = '剪贴板内容 clipboard ✓'; // i18n-keep: UTF-8 round-trip payload
    expect(guacDecodeBase64(guacEncodeBase64(text))).toBe(text);
    // Matches standard base64 (UTF-8 bytes)
    expect(guacEncodeBase64('abc')).toBe(btoa('abc'));
  });

  it('reports a browser download through the Modal audit endpoint (including the ticket)', async () => {
    Object.assign(URL, {
      createObjectURL: jest.fn(() => 'blob:mock'),
      revokeObjectURL: jest.fn(),
    });
    const fsObj = {
      index: 0,
      requestInputStream: jest.fn((name: string, cb: (s: unknown, m: string) => void) => {
        const stream = {
          sendAck: jest.fn(),
          onblob: undefined as undefined | ((d: string) => void),
          onend: undefined as undefined | (() => void),
        };
        cb(stream, name === '/' ? 'text/json' : 'text/plain');
        if (name === '/') {
          stream.onblob?.(
            btoa(
              JSON.stringify([
                { name: 'a.log', directory: false, mimetype: 'text/plain', size: 4 },
              ]),
            ),
          );
        } else {
          stream.onblob?.(btoa('data'));
        }
        stream.onend?.();
      }),
      createOutputStream: jest.fn(),
    };
    const { getByTestId, findByTestId } = renderModal(true, { protocol: 'ssh' });
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    lastClient().onfilesystem?.(fsObj, '/');
    const toggle = getByTestId('remote-fs-toggle') as HTMLButtonElement;
    await waitForUI(() => expect(toggle.disabled).toBe(false));
    fireEvent.click(toggle);
    fireEvent.click(await findByTestId('remote-fs-download-a.log'));
    await waitForUI(() => expect(mockedReport).toHaveBeenCalled());
    expect(mockedReport).toHaveBeenCalledWith({
      action: 'download',
      path: '/a.log',
      result: 'ok',
      sizeBytes: 4,
      attempts: 1,
      ticket: 'tk-9',
    });
  });
});
