/**
 * RemoteDesktopPanel main-panel tests (split from index.test.tsx): container-agnostic,
 * connection state, file-download triggering, copy-to-local, and SSH file-browser toggle.
 * guacamole-common-js is fully mocked (jsdom has no real WS).
 */
import { fireEvent, render, waitFor } from '@testing-library/react';
import React from 'react';
import { guacEncodeBase64, RemoteDesktopPanel } from './index';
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

beforeEach(() => {
  jest.clearAllMocks();
});


describe('RemoteDesktopPanel', () => {
  it('shows a spinner while connecting and reaches connected state', async () => {
    const { queryByText, getByTestId } = render(
      <RemoteDesktopPanel active params={BASE_PARAMS} ticketClient={fakeTicketClient()} />,
    );
    expect(getByTestId('remote-desktop-panel')).toBeTruthy();
    expect(getByTestId('remote-stage')).toBeTruthy();
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    await waitForUI(() => expect(queryByText(/正在建立桌面会话/)).toBeNull()); // i18n-keep: spinner tip from src/components/RemoteDesktop/RemoteDesktopPanel.tsx
  });

  it('shows an error banner with retry on connection failure (onRetry forwarded)', async () => {
    const onRetry = jest.fn();
    const ticketClient = fakeTicketClient({
      issueTicket: jest.fn().mockRejectedValue(new Error('tunnel closed')),
    });
    const { findByTestId, getByText } = render(
      <RemoteDesktopPanel
        active
        params={BASE_PARAMS}
        ticketClient={ticketClient}
        onRetry={onRetry}
      />,
    );
    await waitForUI(() => expect(findByTestId('remote-error-notice')).toBeTruthy());
    fireEvent.click(getByText('重试')); // i18n-keep: retry button from src/components/RemoteDesktop/RemoteErrorNotice.tsx
    expect(onRetry).toHaveBeenCalled();
  });

  it('auto-triggers a browser download with a notification on file arrival', async () => {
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
    const notify = jest.fn();
    try {
      const { unmount } = render(
        <RemoteDesktopPanel
          active
          params={BASE_PARAMS}
          ticketClient={fakeTicketClient()}
          notify={notify}
        />,
      );
      await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
      const stream = fakeInputStream();
      lastClient().onfile(stream.stream, 'remote-dump.txt', 'text/plain');
      stream.emitBlob(btoa('part-1'));
      stream.emitEnd();

      await waitForUI(() => expect(clicks).toContain('remote-dump.txt'));
      expect(urlMock.createObjectURL).toHaveBeenCalled();
      expect(urlMock.revokeObjectURL).toHaveBeenCalledWith('blob:mock');
      expect(notify).toHaveBeenCalledWith('success', '已下载 remote-dump.txt'); // i18n-keep: notification from src/components/RemoteDesktop/RemoteDesktopPanel.tsx
      unmount();
    } finally {
      createSpy.mockRestore();
    }
  });

  it('copy-to-local: reports success when navigator.clipboard is writable', async () => {
    const writeText = jest.fn().mockResolvedValue(undefined);
    Object.assign(navigator, { clipboard: { writeText } });
    const notify = jest.fn();
    const { getByText } = render(
      <RemoteDesktopPanel
        active
        params={BASE_PARAMS}
        ticketClient={fakeTicketClient()}
        notify={notify}
      />,
    );
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    const stream = fakeInputStream();
    lastClient().onclipboard(stream.stream, 'text/plain');
    stream.emitBlob(guacEncodeBase64('remote text'));
    stream.emitEnd();

    const btn = await waitForUI(() => getByText(/复制到本地/)); // i18n-keep: button from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    fireEvent.click(btn);
    await waitForUI(() => expect(writeText).toHaveBeenCalledWith('remote text'));
    expect(notify).toHaveBeenCalledWith('success', '已复制到本地剪贴板'); // i18n-keep: notification from src/components/RemoteDesktop/RemoteDesktopPanel.tsx
  });

  it('copy-to-local: reports failure when clipboard write throws', async () => {
    const writeText = jest.fn().mockRejectedValue(new Error('denied'));
    Object.assign(navigator, { clipboard: { writeText } });
    const notify = jest.fn();
    const { getByText } = render(
      <RemoteDesktopPanel
        active
        params={BASE_PARAMS}
        ticketClient={fakeTicketClient()}
        notify={notify}
      />,
    );
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    const stream = fakeInputStream();
    lastClient().onclipboard(stream.stream, 'text/plain');
    stream.emitBlob(guacEncodeBase64('x'));
    stream.emitEnd();
    fireEvent.click(await waitForUI(() => getByText(/复制到本地/))); // i18n-keep: button from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    await waitForUI(() =>
      expect(notify).toHaveBeenCalledWith('error', '复制失败（浏览器剪贴板权限）'), // i18n-keep: notification from src/components/RemoteDesktop/RemoteDesktopPanel.tsx
    );
  });

  it('falls back to antd message when notify is absent (success and failure paths)', async () => {
    const antd = require('antd');
    const successSpy = jest.spyOn(antd.message, 'success').mockImplementation(() => ({}) as never);
    const errorSpy = jest.spyOn(antd.message, 'error').mockImplementation(() => ({}) as never);
    const writeText = jest.fn().mockResolvedValue(undefined);
    Object.assign(navigator, { clipboard: { writeText } });
    try {
      const { getByText } = render(
        <RemoteDesktopPanel active params={BASE_PARAMS} ticketClient={fakeTicketClient()} />,
      );
      await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
      const stream = fakeInputStream();
      lastClient().onclipboard(stream.stream, 'text/plain');
      stream.emitBlob(guacEncodeBase64('y'));
      stream.emitEnd();
      fireEvent.click(await waitForUI(() => getByText(/复制到本地/))); // i18n-keep: button from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
      await waitForUI(() => expect(successSpy).toHaveBeenCalledWith('已复制到本地剪贴板')); // i18n-keep: notification from src/components/RemoteDesktop/RemoteDesktopPanel.tsx

      // Failure path: clipboard rejects → message.error
      writeText.mockRejectedValueOnce(new Error('denied'));
      fireEvent.click(getByText(/复制到本地/)); // i18n-keep: button from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
      await waitForUI(() => expect(errorSpy).toHaveBeenCalledWith('复制失败（浏览器剪贴板权限）')); // i18n-keep: notification from src/components/RemoteDesktop/RemoteDesktopPanel.tsx
    } finally {
      successSpy.mockRestore();
      errorSpy.mockRestore();
    }
  });

  it('passes stageHeight through to the canvas style', () => {
    const { getByTestId } = render(
      <RemoteDesktopPanel
        active={false}
        params={BASE_PARAMS}
        ticketClient={fakeTicketClient()}
        height={320}
      />,
    );
    expect((getByTestId('remote-stage') as HTMLElement).style.height).toBe('320px');
  });

  it('SSH file browsing: expands only after the SFTP object is reported; toggling keeps stage mounted', async () => {
    const { getByTestId, queryByTestId } = render(
      <RemoteDesktopPanel
        active
        params={{ agentId: 'agent-1', protocol: 'ssh' }}
        ticketClient={fakeTicketClient()}
        notify={jest.fn()}
      />,
    );
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    const toggle = () => getByTestId('remote-fs-toggle') as HTMLButtonElement;
    // Before the SFTP object is reported: button disabled, browser cannot expand
    expect(toggle().disabled).toBe(true);

    // guacd sends the filesystem instruction → hook reports the object → button ready
    const fsObj = {
      index: 0,
      requestInputStream: jest.fn(),
      createOutputStream: jest.fn(),
    };
    lastClient().onfilesystem?.(fsObj, '/');
    await waitForUI(() => expect(toggle().disabled).toBe(false));

    // Expand: browser renders and requests the root directory; stage must stay mounted (pixel surface cannot be recreated)
    fireEvent.click(toggle());
    expect(getByTestId('remote-file-browser')).toBeTruthy();
    expect(getByTestId('remote-stage')).toBeTruthy();
    expect(fsObj.requestInputStream).toHaveBeenCalledWith('/', expect.any(Function));

    // Collapse: browser unmounts, stage stays mounted
    fireEvent.click(toggle());
    expect(queryByTestId('remote-file-browser')).toBeNull();
    expect(getByTestId('remote-stage')).toBeTruthy();
  });

  it('SSH file-op audit: panel injects the ticket into the audit callback (§15.1 end-to-end)', async () => {
    const urlMock = { createObjectURL: jest.fn(() => 'blob:mock'), revokeObjectURL: jest.fn() };
    Object.assign(URL, urlMock);
    const audit = jest.fn();
    // Path-aware fake: directory listing returns a dir body, download returns a file stream (synchronous replies)
    const fsObj = {
      index: 0,
      requestInputStream: jest.fn((name: string, cb: (s: unknown, m: string) => void) => {
        const stream = {
          sendAck: jest.fn(),
          onblob: undefined as undefined | ((d: string) => void),
          onend: undefined as undefined | (() => void),
        };
        cb(stream, name === '/' ? 'text/json' : 'text/plain');
        // onblob/onend are registered synchronously before cb returns, so feed them immediately
        if (name === '/') {
          stream.onblob?.(
            btoa(
              JSON.stringify([
                { name: 'a.txt', directory: false, mimetype: 'text/plain', size: 4 },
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
    const { getByTestId, findByTestId } = render(
      <RemoteDesktopPanel
        active
        params={{ agentId: 'agent-1', protocol: 'ssh' }}
        ticketClient={fakeTicketClient()}
        notify={jest.fn()}
        audit={audit}
      />,
    );
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    lastClient().onfilesystem?.(fsObj, '/');
    // Before SFTP readiness (state flush) the button is disabled and clicks cannot expand
    await waitForUI(() =>
      expect(getByTestId('remote-fs-toggle') as HTMLButtonElement).toHaveProperty(
        'disabled',
        false,
      ),
    );
    fireEvent.click(getByTestId('remote-fs-toggle') as HTMLButtonElement);
    fireEvent.click(await findByTestId('remote-fs-download-a.txt'));
    await waitForUI(() =>
      expect(audit).toHaveBeenCalledWith({
        action: 'download',
        path: '/a.txt',
        result: 'ok',
        sizeBytes: 4,
        attempts: 1,
        ticket: 'tk-1',
      }),
    );
  });

  it('browser works without audit (callback is optional)', async () => {
    const { getByTestId } = render(
      <RemoteDesktopPanel
        active
        params={{ agentId: 'agent-1', protocol: 'ssh' }}
        ticketClient={fakeTicketClient()}
        notify={jest.fn()}
      />,
    );
    await waitForUI(() => expect(MockedClient).toHaveBeenCalled());
    lastClient().onfilesystem?.(
      { index: 0, requestInputStream: jest.fn(), createOutputStream: jest.fn() },
      '/',
    );
    await waitForUI(() =>
      expect(getByTestId('remote-fs-toggle') as HTMLButtonElement).toHaveProperty(
        'disabled',
        false,
      ),
    );
    fireEvent.click(getByTestId('remote-fs-toggle') as HTMLButtonElement);
    expect(getByTestId('remote-file-browser')).toBeTruthy();
  });
});
