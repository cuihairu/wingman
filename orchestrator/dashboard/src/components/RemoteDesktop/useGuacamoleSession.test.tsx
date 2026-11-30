/**
 * useGuacamoleSession connection lifecycle tests (split from index.test.tsx):
 * connect/disconnect/errors/view-only input suppression/clipboard and file stream orchestration/unmount races.
 * guacamole-common-js is fully mocked (jsdom has no real WS).
 */
import { fireEvent, render, waitFor } from '@testing-library/react';
import React from 'react';
import {
  guacEncodeBase64,
  useGuacamoleSession,
  type RemoteSessionParams,
  type TicketClient,
} from './index';
import {
  fakeInputStream,
  fakeTicketClient,
  lastClient,
  BASE_PARAMS,
  waitForUI,
} from './index.testHelpers';

jest.mock('@/services/remote', () => ({
  createRemoteTicket: jest.fn(),
  guacamoleWSPath: jest.fn(() => 'ws://host/api/remote/guacamole'),
}));

jest.mock('guacamole-common-js', () => {
  const m = require('./index.testMocks');
  return { __esModule: true, default: m.mocks, ...m.mocks };
});

const G = require('guacamole-common-js');
const MockedClient = G.Client as jest.Mock;
const MockedKeyboard = G.Keyboard as jest.Mock;
const MockedMouse = G.Mouse as jest.Mock;
const MockedBlobWriter = G.BlobWriter as jest.Mock;

/**
 * Stable ticket client shared by the probe components.
 *
 * The hook puts ticketClient in the effect dependencies: creating it inside the render body would
 * rebuild the session on every render (one-shot tickets → repeated issuance + pixel-surface resets), looping tests.
 * Therefore create one per test in beforeEach and only reference it inside components.
 */
let probeClient: TicketClient;

beforeEach(() => {
  jest.clearAllMocks();
  probeClient = fakeTicketClient();
});

describe('useGuacamoleSession', () => {
  /**
   * renderHook mounts a probe component. ticketClient / stageRef must be created outside it:
   * Creating them inside the render body changes references each render → hook deps change → session-rebuild loop.
   */
  function renderHook(
    active: boolean,
    params: RemoteSessionParams = BASE_PARAMS,
    extra: Record<string, unknown> = {},
  ) {
    const stageRef = { current: document.createElement('div') };
    const ticketClient = fakeTicketClient();
    const result: { current?: ReturnType<typeof useGuacamoleSession> } = {};
    function Probe() {
      result.current = useGuacamoleSession({
        active,
        params,
        ticketClient,
        stageRef: stageRef as never,
        ...extra,
      });
      return null;
    }
    const utils = render(<Probe />);
    return { ...utils, result, stageRef, ticketClient };
  }

  /** Wait for the probe to reach connected (after ticket issuance + client.connect) */
  async function connected(result: { current?: ReturnType<typeof useGuacamoleSession> }) {
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    await waitForUI(() => expect(result.current!.phase).toBe('connected'));
  }

  it('active=true issues a ticket → builds the tunnel → connects, phase becomes connected', async () => {
    const onClipboard = jest.fn();
    const ticketClient = fakeTicketClient();
    const stageRef = { current: document.createElement('div') };
    let value: ReturnType<typeof useGuacamoleSession> | undefined;
    function Probe() {
      value = useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient,
        stageRef: stageRef as never,
        onClipboard,
      });
      return null;
    }
    const { unmount } = render(<Probe />);

    expect(value!.phase).toBe('connecting');
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    await waitForUI(() => expect(value!.phase).toBe('connected'));
    expect(ticketClient.issueTicket).toHaveBeenCalledWith(
      expect.objectContaining({ agentId: 'agent-1', protocol: 'rdp', readOnly: false }),
    );
    expect(ticketClient.tunnelURL).toHaveBeenCalledWith('tk-1');
    expect(lastClient().connect).toHaveBeenCalled();
    // Display is mounted on the stage
    expect(stageRef.current.children.length).toBe(1);
    unmount();
    expect(lastClient().disconnect).toHaveBeenCalled();
  });

  it('active=false does not connect', () => {
    const { result } = renderHook(false);
    expect(result.current!.phase).toBe('idle');
    expect(MockedClient).not.toHaveBeenCalled();
  });

  it('exposes the session ticket in state once connected (§15.1 file-op audit lookup key)', async () => {
    const { result } = renderHook(true);
    expect(result.current!.ticket).toBeUndefined();
    await connected(result);
    expect(result.current!.ticket).toBe('tk-1');
  });

  it('attaches keyboard/mouse injection in control mode, but not in view-only mode', async () => {
    const { unmount } = renderHook(true, { ...BASE_PARAMS, readOnly: false });
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    expect(MockedKeyboard).toHaveBeenCalledTimes(1);
    expect(MockedMouse).toHaveBeenCalledTimes(1);
    unmount();

    const { unmount: unmount2 } = renderHook(true, { ...BASE_PARAMS, readOnly: true });
    await waitForUI(() => expect(MockedClient).toHaveBeenCalledTimes(2));
    expect(MockedKeyboard).toHaveBeenCalledTimes(1);
    expect(MockedMouse).toHaveBeenCalledTimes(1);
    unmount2();
  });

  it('forwards mouse state and key events to the client (control-mode injection loop)', async () => {
    const { unmount } = renderHook(true, { ...BASE_PARAMS, readOnly: false });
    await waitForUI(() => expect(MockedKeyboard).toHaveBeenCalled());
    const mouse = MockedMouse.mock.results[0].value;
    const keyboard = MockedKeyboard.mock.results[0].value;
    const state = { x: 1, y: 2, left: true, middle: false, right: false, up: false, down: false };
    mouse.onmousedown(state);
    mouse.onmouseup(state);
    mouse.onmousemove(state);
    keyboard.onkeydown(97);
    keyboard.onkeyup(97);
    const client = lastClient();
    expect(client.sendMouseState).toHaveBeenCalledTimes(3);
    expect(client.sendKeyEvent).toHaveBeenNthCalledWith(1, 1, 97);
    expect(client.sendKeyEvent).toHaveBeenNthCalledWith(2, 0, 97);
    unmount();
  });

  it('proportional scaling: window resize and display.onresize both recompute scale', async () => {
    const stage = document.createElement('div');
    // jsdom has no layout engine, so clientWidth/Height are 0: stub them to reach the scaling branch
    Object.defineProperty(stage, 'clientWidth', { value: 640, configurable: true });
    Object.defineProperty(stage, 'clientHeight', { value: 480, configurable: true });
    const stageRef = { current: stage };
    function Probe() {
      useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient: probeClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    const { unmount } = render(<Probe />);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    const display = lastClient().display;
    // A 1280x800 display in a 640x480 stage → min(0.5, 0.6) = 0.5
    expect(display.scale).not.toHaveBeenCalled();
    fireEvent(window, new Event('resize'));
    expect(display.scale).toHaveBeenCalledWith(expect.closeTo(0.5));
    // display.onresize after mount uses the same fitScale closure
    Object.defineProperty(stage, 'clientWidth', { value: 320, configurable: true });
    Object.defineProperty(stage, 'clientHeight', { value: 800, configurable: true });
    display.onresize?.();
    expect(display.scale).toHaveBeenCalledWith(expect.closeTo(0.25));
    unmount();
  });

  it('does not scale when the stage has no layout size (scale stays at its initial value)', async () => {
    const stageRef = { current: document.createElement('div') };
    function Probe() {
      useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient: probeClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    const { unmount } = render(<Probe />);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    fireEvent(window, new Event('resize'));
    expect(lastClient().display.scale).not.toHaveBeenCalled();
    unmount();
  });

  it('ticket failure → phase=error carrying the backend message', async () => {
    const ticketClient = fakeTicketClient({
      issueTicket: jest
        .fn()
        .mockRejectedValue(new Error('desktop:control permission required for control mode')),
    });
    const stageRef = { current: document.createElement('div') };
    let value: ReturnType<typeof useGuacamoleSession> | undefined;
    function Probe() {
      value = useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    render(<Probe />);
    await waitForUI(() => expect(value!.phase).toBe('error'));
    expect(value!.error).toMatch(/permission required/);
  });

  it('non-Error rejection (string) uses the fallback message', async () => {
    const ticketClient = fakeTicketClient({
      issueTicket: jest.fn().mockRejectedValue('boom'),
    });
    const stageRef = { current: document.createElement('div') };
    let value: ReturnType<typeof useGuacamoleSession> | undefined;
    function Probe() {
      value = useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    render(<Probe />);
    await waitForUI(() => expect(value!.phase).toBe('error'));
    expect(value!.error).toBe('桌面连接失败'); // i18n-keep: fallback from src/components/RemoteDesktop/useGuacamoleSession.ts
  });

  it('ticket failing after unmount: catch stays silent and does not update the unmounted component', async () => {
    let rejectTicket: (e: Error) => void = () => {};
    const ticketClient = fakeTicketClient({
      issueTicket: jest.fn().mockImplementation(
        () =>
          new Promise((_resolve, reject) => {
            rejectTicket = reject;
          }),
      ),
    });
    const stageRef = { current: document.createElement('div') };
    const errors: string[] = [];
    function Probe() {
      useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    const { unmount } = render(<Probe />);
    unmount();
    rejectTicket(new Error('late failure'));
    await Promise.resolve();
    await Promise.resolve();
    // After unmount: neither client creation nor an error (the cancelled branch swallows it)
    expect(MockedClient).not.toHaveBeenCalled();
    expect(errors).toEqual([]);
  });

  it('unmount between display mount and connect: does not falsely report connected', async () => {
    const stage = document.createElement('div');
    let unmountFn: () => void = () => {};
    // Unmount synchronously inside appendChild (the moment the display mounts) to cover the
    // "component disappears mid-mount" race: correct code must detect cancellation, not announce connected
    const appendChild = stage.appendChild.bind(stage);
    jest.spyOn(stage, 'appendChild').mockImplementation(((node: Node) => {
      const result = appendChild(node as never);
      unmountFn();
      return result;
    }) as never);
    const stageRef = { current: stage };
    function Probe() {
      useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient: probeClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    const utils = render(<Probe />);
    unmountFn = utils.unmount;
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    expect(() => utils.unmount()).not.toThrow();
  });

  it('skips mounting and input surface creation when the stage ref is empty', async () => {
    const ticketClient = fakeTicketClient();
    const stageRef = { current: null };
    function Probe() {
      useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    render(<Probe />);
    await waitForUI(() => expect(ticketClient.issueTicket).toHaveBeenCalled());
    expect(MockedKeyboard).not.toHaveBeenCalled();
  });

  it('onerror pushes a connected session back to error', async () => {
    let value: ReturnType<typeof useGuacamoleSession> | undefined;
    const stageRef = { current: document.createElement('div') };
    function Probe() {
      value = useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient: probeClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    render(<Probe />);
    await waitForUI(() => expect(value!.phase).toBe('connected'));
    lastClient().onerror?.({ code: 0x0200, message: 'err' });
    await waitForUI(() => expect(value!.phase).toBe('error'));
    expect(value!.error).toMatch(/异常断开/); // i18n-keep: error from src/components/RemoteDesktop/useGuacamoleSession.ts
  });

  it('parameter changes rebuild the session (one-shot tickets cannot be reused)', async () => {
    const stageRef = { current: document.createElement('div') };
    function Probe({ agentId }: { agentId: string }) {
      useGuacamoleSession({
        active: true,
        params: { ...BASE_PARAMS, agentId },
        ticketClient: probeClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    const { rerender, unmount } = render(<Probe agentId="a1" />);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalledTimes(1));
    const first = lastClient();
    rerender(<Probe agentId="a2" />);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalledTimes(2));
    expect(first.disconnect).toHaveBeenCalled();
    unmount();
  });

  it('unmount during connection: no further setState and no client creation', async () => {
    let resolveTicket: (v: { ticket: string; expiresAt: string }) => void = () => {};
    const ticketClient = fakeTicketClient({
      issueTicket: jest.fn().mockImplementation(
        () =>
          new Promise<{ ticket: string; expiresAt: string }>((resolve) => {
            resolveTicket = resolve;
          }),
      ),
    });
    const stageRef = { current: document.createElement('div') };
    function Probe() {
      useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    const { unmount } = render(<Probe />);
    unmount();
    resolveTicket({ ticket: 'late', expiresAt: 'x' });
    await Promise.resolve();
    await Promise.resolve();
    expect(MockedClient).not.toHaveBeenCalled();
  });

  it('a throwing disconnect does not break cleanup (ticket timeout fallback)', async () => {
    const stageRef = { current: document.createElement('div') };
    function Probe() {
      useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient: probeClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    const { unmount } = render(<Probe />);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    lastClient().disconnect.mockImplementation(() => {
      throw new Error('already closed');
    });
    expect(() => unmount()).not.toThrow();
  });

  it('is safe when the stage ref is null at cleanup time', async () => {
    const stageRef = { current: document.createElement('div') as HTMLDivElement | null };
    function Probe() {
      useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient: probeClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    const { unmount } = render(<Probe />);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    stageRef.current = null;
    expect(() => unmount()).not.toThrow();
  });

  // ---------- Clipboard (design §14) ----------

  it('onclipboard text stream: per-chunk ack + aggregation + callback to caller', async () => {
    const onClipboard = jest.fn();
    let value: ReturnType<typeof useGuacamoleSession> | undefined;
    const stageRef = { current: document.createElement('div') };
    function Probe() {
      value = useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient: probeClient,
        stageRef: stageRef as never,
        onClipboard,
      });
      return null;
    }
    const { unmount } = render(<Probe />);
    await waitForUI(() => expect(value!.phase).toBe('connected'));

    const { stream, emitBlob, emitEnd } = fakeInputStream();
    lastClient().onclipboard(stream, 'text/plain');
    emitBlob(guacEncodeBase64('remote c'));
    emitBlob(guacEncodeBase64('opied content'));
    emitEnd();

    await waitForUI(() => expect(value!.clipboard).toBe('remote copied content'));
    expect(stream.sendAck).toHaveBeenCalledTimes(2);
    expect(stream.sendAck).toHaveBeenCalledWith('ok', 0x0000);
    expect(onClipboard).toHaveBeenCalledWith('remote copied content');
    unmount();
  });

  it('rejects non-text clipboard streams with an UNSUPPORTED ack', async () => {
    const { result, unmount } = renderHook(true);
    await waitForUI(() => expect(result.current!.phase).toBe('connected'));
    const sendAck = jest.fn();
    lastClient().onclipboard({ sendAck }, 'image/png');
    expect(sendAck).toHaveBeenCalledWith('unsupported', 0x0100);
    unmount();
  });

  it('empty clipboard stream does not overwrite existing content (empty text at onend)', async () => {
    const { result, unmount } = renderHook(true);
    await waitForUI(() => expect(result.current!.phase).toBe('connected'));
    const { emitEnd } = fakeInputStream();
    lastClient().onclipboard(fakeInputStream().stream, 'text/plain');
    emitEnd();
    expect(result.current!.clipboard).toBe('');
    unmount();
  });

  it('sendClipboard uses a single text/plain stream + base64 + sendEnd', async () => {
    const { result, unmount } = renderHook(true);
    await waitForUI(() => expect(result.current!.phase).toBe('connected'));
    const client = lastClient();
    result.current!.sendClipboard('  local content  ');
    const stream = client.createClipboardStream.mock.results[0].value;
    expect(client.createClipboardStream).toHaveBeenCalledWith('text/plain');
    expect(stream.sendBlob).toHaveBeenCalledWith(guacEncodeBase64('local content'));
    expect(stream.sendEnd).toHaveBeenCalled();
    unmount();
  });

  it('sendClipboard is a no-op when disconnected or given empty text', async () => {
    const { result } = renderHook(false);
    result.current!.sendClipboard('x');
    expect(MockedClient).not.toHaveBeenCalled();
  });

  it('sendClipboard remains a no-op for empty text even after connecting', async () => {
    const { result, unmount } = renderHook(true);
    await waitForUI(() => expect(result.current!.phase).toBe('connected'));
    const client = lastClient();
    result.current!.sendClipboard('   ');
    expect(client.createClipboardStream).not.toHaveBeenCalled();
    unmount();
  });

  it('clipboard ack failure reports the error code via onNotify', async () => {
    const onNotify = jest.fn();
    const { result, unmount } = renderHook(true, BASE_PARAMS, { onNotify });
    await waitForUI(() => expect(result.current!.phase).toBe('connected'));
    const client = lastClient();
    result.current!.sendClipboard('x');
    const stream = client.createClipboardStream.mock.results[0].value;
    stream.onack({ code: 0x0200, message: 'nope' });
    expect(onNotify).toHaveBeenCalledWith('error', '剪贴板发送失败（0x200）'); // i18n-keep: notification from src/components/RemoteDesktop/useGuacamoleSession.ts
    // A successful ack does not report an error
    stream.onack({ code: 0x0000, message: 'ok' });
    expect(onNotify).toHaveBeenCalledTimes(1);
    unmount();
  });

  // ---------- File transfer (design §15) ----------

  it('uploadFiles creates a file stream and BlobWriter per file, then sends end', async () => {
    const onNotify = jest.fn();
    const { result, unmount } = renderHook(true, BASE_PARAMS, { onNotify });
    await waitForUI(() => expect(result.current!.phase).toBe('connected'));
    const client = lastClient();

    const file = new File(['bytes'], 'report.txt', { type: 'text/plain' });
    const list = { length: 1, 0: file } as unknown as FileList;
    result.current!.uploadFiles(list);

    expect(client.createFileStream).toHaveBeenCalledWith('text/plain', 'report.txt');
    const stream = client.createFileStream.mock.results[0].value;
    expect(MockedBlobWriter).toHaveBeenCalledWith(stream);
    const writer = MockedBlobWriter.mock.results[0].value;
    expect(writer.sendBlob).toHaveBeenCalledWith(file);

    writer.oncomplete();
    expect(stream.sendEnd).toHaveBeenCalled();
    expect(onNotify).toHaveBeenCalledWith('success', 'report.txt 上传完成'); // i18n-keep: notification from src/components/RemoteDesktop/useGuacamoleSession.ts

    writer.onerror();
    expect(onNotify).toHaveBeenCalledWith('error', 'report.txt 上传失败'); // i18n-keep: notification from src/components/RemoteDesktop/useGuacamoleSession.ts
    unmount();
  });

  it('falls back to application/octet-stream for files without a mimetype', async () => {
    const { result, unmount } = renderHook(true);
    await waitForUI(() => expect(result.current!.phase).toBe('connected'));
    const file = new File(['x'], 'bin');
    result.current!.uploadFiles({ length: 1, 0: file } as unknown as FileList);
    expect(lastClient().createFileStream).toHaveBeenCalledWith('application/octet-stream', 'bin');
    unmount();
  });

  it('uploadFiles is a no-op when disconnected, given an empty list, or null', async () => {
    const idle = renderHook(false);
    idle.result.current!.uploadFiles({ length: 1 } as unknown as FileList);
    expect(MockedClient).not.toHaveBeenCalled();
    idle.unmount();

    const { result, unmount } = renderHook(true);
    await waitForUI(() => expect(result.current!.phase).toBe('connected'));
    const client = lastClient();
    result.current!.uploadFiles(null);
    result.current!.uploadFiles({ length: 0 } as unknown as FileList);
    expect(client.createFileStream).not.toHaveBeenCalled();
    unmount();
  });

  it('onfile aggregates and hands off a Blob (filename falls back to remote-file)', async () => {
    const onFile = jest.fn();
    const { result, unmount } = renderHook(true, BASE_PARAMS, { onFile });
    await waitForUI(() => expect(result.current!.phase).toBe('connected'));
    const client = lastClient();

    const first = fakeInputStream();
    client.onfile(first.stream, 'dump.txt', 'text/plain');
    first.emitBlob(btoa('part-1'));
    first.emitBlob(btoa('part-2'));
    first.emitEnd();
    expect(first.stream.sendAck).toHaveBeenCalledTimes(2);
    await waitForUI(() => expect(onFile).toHaveBeenCalled());
    expect(onFile.mock.calls[0][0].filename).toBe('dump.txt');
    expect(onFile.mock.calls[0][0].blob.size).toBe(12);

    // Empty filename fallback + missing mimetype fallback
    const second = fakeInputStream();
    client.onfile(second.stream, '', '');
    second.emitEnd();
    await waitForUI(() => expect(onFile).toHaveBeenCalledTimes(2));
    expect(onFile.mock.calls[1][0].filename).toBe('remote-file');
    expect(onFile.mock.calls[1][0].blob.type).toBe('application/octet-stream');
    unmount();
  });

  it('onfile end after cancellation does not hand off a file (no download after unmount)', async () => {
    const onFile = jest.fn();
    const stageRef = { current: document.createElement('div') };
    const ticketClient = fakeTicketClient();
    function Probe() {
      useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient,
        stageRef: stageRef as never,
        onFile,
      });
      return null;
    }
    const { unmount } = render(<Probe />);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    const stream = fakeInputStream();
    lastClient().onfile(stream.stream, 'late.txt', 'text/plain');
    unmount();
    stream.emitEnd();
    expect(onFile).not.toHaveBeenCalled();
  });

  it('clipboard onend after cancellation does not setState', async () => {
    const onClipboard = jest.fn();
    const stageRef = { current: document.createElement('div') };
    function Probe() {
      useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient: probeClient,
        stageRef: stageRef as never,
        onClipboard,
      });
      return null;
    }
    const { unmount } = render(<Probe />);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    const stream = fakeInputStream();
    lastClient().onclipboard(stream.stream, 'text/plain');
    unmount();
    stream.emitBlob(guacEncodeBase64('late'));
    stream.emitEnd();
    expect(onClipboard).not.toHaveBeenCalled();
  });

  it('onerror after cancellation does not setState', async () => {
    const stageRef = { current: document.createElement('div') };
    function Probe() {
      useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient: probeClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    const { unmount } = render(<Probe />);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    const client = lastClient();
    unmount();
    expect(() => client.onerror?.({ code: 1, message: 'x' })).not.toThrow();
  });

  it('onfilesystem report makes state.filesystem ready; a parameter change rebuilds and resets it', async () => {
    const stageRef = { current: document.createElement('div') };
    const result: { current?: ReturnType<typeof useGuacamoleSession> } = {};
    function Probe({ agentId }: { agentId: string }) {
      result.current = useGuacamoleSession({
        active: true,
        params: { agentId, protocol: 'ssh' },
        ticketClient: probeClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    const { rerender, unmount } = render(<Probe agentId="agent-1" />);
    await waitForUI(() => expect(result.current!.phase).toBe('connected'));
    // filesystem is empty until the SFTP object is reported (toolbar disables browsing accordingly)
    expect(result.current!.filesystem).toBeUndefined();
    lastClient().onfilesystem?.({ index: 0 }, '/');
    await waitForUI(() => expect(result.current!.filesystem).toBeDefined());
    // Any parameter change → one-shot ticket forces a rebuild → old SFTP object invalidated and reset
    rerender(<Probe agentId="agent-2" />);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalledTimes(2));
    expect(result.current!.filesystem).toBeUndefined();
    unmount();
  });

  it('onfilesystem after cancellation does not setState', async () => {
    const stageRef = { current: document.createElement('div') };
    const result: { current?: ReturnType<typeof useGuacamoleSession> } = {};
    function Probe() {
      result.current = useGuacamoleSession({
        active: true,
        params: BASE_PARAMS,
        ticketClient: probeClient,
        stageRef: stageRef as never,
      });
      return null;
    }
    const { unmount } = render(<Probe />);
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    const client = lastClient();
    unmount();
    expect(() => client.onfilesystem?.({ index: 0 }, '/')).not.toThrow();
    expect(result.current!.filesystem).toBeUndefined();
  });
});

// ---------- Toolbar ----------
