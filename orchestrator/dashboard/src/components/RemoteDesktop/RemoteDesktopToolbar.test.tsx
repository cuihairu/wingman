/**
 * RemoteDesktopToolbar tests (split from index.test.tsx): view-only hides input controls,
 * VNC has no file block, upload resets, SSH file-browser toggle, clipboard send and copy.
 * guacamole-common-js is fully mocked (jsdom has no real WS).
 */
import { fireEvent, render } from '@testing-library/react';
import React from 'react';
import { RemoteDesktopToolbar } from './index';

jest.mock('@/services/remote', () => ({
  createRemoteTicket: jest.fn(),
  guacamoleWSPath: jest.fn(() => 'ws://host/api/remote/guacamole'),
}));

jest.mock('guacamole-common-js', () => {
  const m = require('./index.testMocks');
  return { __esModule: true, default: m.mocks, ...m.mocks };
});

beforeEach(() => {
  jest.clearAllMocks();
});


describe('RemoteDesktopToolbar', () => {
  const noop = () => {};

  it('control mode: mode bar + clipboard send + file controls (rdp)', () => {
    const { getByText, getByPlaceholderText, getByTestId } = render(
      <RemoteDesktopToolbar
        protocol="rdp"
        readOnly={false}
        record={false}
        clipboard=""
        onSendClipboard={noop}
        onCopyToLocal={noop}
        onUploadFiles={noop}
      />,
    );
    expect(getByText(/接管模式/)).toBeTruthy(); // i18n-keep: mode text from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    expect(getByPlaceholderText('输入文本发送到远端剪贴板')).toBeTruthy(); // i18n-keep: placeholder from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    expect(getByTestId('remote-file-input')).toBeTruthy();
    expect(getByText(/驱动器重定向/)).toBeTruthy(); // i18n-keep: hint from src/components/RemoteDesktop/types.ts
  });

  it('view-only mode: hides input controls, disables upload, and states that input is not injected', () => {
    const { queryByPlaceholderText, getByText } = render(
      <RemoteDesktopToolbar
        protocol="ssh"
        readOnly
        record={false}
        clipboard=""
        onSendClipboard={noop}
        onCopyToLocal={noop}
        onUploadFiles={noop}
      />,
    );
    expect(queryByPlaceholderText('输入文本发送到远端剪贴板')).toBeNull(); // i18n-keep: placeholder from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    expect(getByText(/监看模式：键鼠输入不注入远端/)).toBeTruthy(); // i18n-keep: hint from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    const btn = getByText(/上传文件/).closest('button'); // i18n-keep: button from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    expect(btn!.disabled).toBe(true);
  });

  it('vnc: no file UI block is rendered', () => {
    const { queryByTestId, queryByText } = render(
      <RemoteDesktopToolbar
        protocol="vnc"
        readOnly={false}
        record={false}
        clipboard=""
        onSendClipboard={noop}
        onCopyToLocal={noop}
        onUploadFiles={noop}
      />,
    );
    expect(queryByTestId('remote-file-input')).toBeNull();
    expect(queryByText(/上传文件/)).toBeNull(); // i18n-keep: button from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
  });

  it('recording shows a red indicator and a note that keystrokes are not recorded', () => {
    const { getByText } = render(
      <RemoteDesktopToolbar
        protocol="vnc"
        readOnly
        record
        clipboard=""
        onSendClipboard={noop}
        onCopyToLocal={noop}
        onUploadFiles={noop}
      />,
    );
    expect(getByText(/会话录制中/)).toBeTruthy(); // i18n-keep: status from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    expect(getByText(/按键内容不会被录入录像/)).toBeTruthy(); // i18n-keep: status from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
  });

  it('shows a placeholder when the clipboard is empty', () => {
    const { getByText } = render(
      <RemoteDesktopToolbar
        protocol="vnc"
        readOnly={false}
        record={false}
        clipboard=""
        onSendClipboard={noop}
        onCopyToLocal={noop}
        onUploadFiles={noop}
      />,
    );
    expect(getByText(/远端复制内容将显示在这里/)).toBeTruthy(); // i18n-keep: hint from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
  });

  it('shows clipboard content and allows copying it locally', () => {
    const onCopyToLocal = jest.fn();
    const { getByText } = render(
      <RemoteDesktopToolbar
        protocol="vnc"
        readOnly={false}
        record={false}
        clipboard="remote text"
        onSendClipboard={noop}
        onCopyToLocal={onCopyToLocal}
        onUploadFiles={noop}
      />,
    );
    expect(getByText('remote text')).toBeTruthy();
    fireEvent.click(getByText(/复制到本地/)); // i18n-keep: button from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    expect(onCopyToLocal).toHaveBeenCalledWith('remote text');
  });

  it('clipboard send: click and Enter both work, empty text is not sent', () => {
    const onSendClipboard = jest.fn();
    const { getByPlaceholderText, getByText } = render(
      <RemoteDesktopToolbar
        protocol="vnc"
        readOnly={false}
        record={false}
        clipboard=""
        onSendClipboard={onSendClipboard}
        onCopyToLocal={noop}
        onUploadFiles={noop}
      />,
    );
    const input = getByPlaceholderText('输入文本发送到远端剪贴板'); // i18n-keep: placeholder from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    // rc-input onPressEnter reads e.key and has a keyLock: keydown sets the lock,
    // keyup releases it — a keydown-only pair would swallow the second Enter, so simulate both
    const pressEnter = () => {
      fireEvent.keyDown(input, { key: 'Enter', code: 'Enter', keyCode: 13 });
      fireEvent.keyUp(input, { key: 'Enter', code: 'Enter', keyCode: 13 });
    };
    fireEvent.change(input, { target: { value: '   ' } });
    // Empty text: button is disabled
    fireEvent.click(getByText(/^发\s?送$/)); // i18n-keep: button from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    // Enter does not send an empty draft either (the disabled button cannot block Enter, so the handler guards too)
    pressEnter();
    expect(onSendClipboard).not.toHaveBeenCalled();

    fireEvent.change(input, { target: { value: '  hello  ' } });
    fireEvent.click(getByText(/^发\s?送$/)); // i18n-keep: button from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    expect(onSendClipboard).toHaveBeenCalledWith('hello');
    // Draft is cleared after sending
    expect((input as HTMLInputElement).value).toBe('');

    fireEvent.change(input, { target: { value: 'again' } });
    pressEnter();
    expect(onSendClipboard).toHaveBeenCalledTimes(2);
    expect(onSendClipboard).toHaveBeenLastCalledWith('again');
  });

  it('upload button clicks the hidden input and resets after file selection', () => {
    const onUploadFiles = jest.fn();
    const { getByText, getByTestId } = render(
      <RemoteDesktopToolbar
        protocol="ssh"
        readOnly={false}
        record={false}
        clipboard=""
        onSendClipboard={noop}
        onCopyToLocal={noop}
        onUploadFiles={onUploadFiles}
      />,
    );
    const input = getByTestId('remote-file-input') as HTMLInputElement;
    const clickSpy = jest.spyOn(input, 'click');
    fireEvent.click(getByText(/^上传文件$/)); // i18n-keep: button from src/components/RemoteDesktop/RemoteDesktopToolbar.tsx
    expect(clickSpy).toHaveBeenCalled();

    const file = new File(['x'], 'a.txt', { type: 'text/plain' });
    fireEvent.change(input, { target: { files: [file] } });
    expect(onUploadFiles).toHaveBeenCalled();
    expect(input.value).toBe('');
  });

  it('canceling selection (empty files) also resets without leaving a stale filename', () => {
    const onUploadFiles = jest.fn();
    const { getByTestId } = render(
      <RemoteDesktopToolbar
        protocol="ssh"
        readOnly={false}
        record={false}
        clipboard=""
        onSendClipboard={noop}
        onCopyToLocal={noop}
        onUploadFiles={onUploadFiles}
      />,
    );
    const input = getByTestId('remote-file-input') as HTMLInputElement;
    Object.defineProperty(input, 'files', { value: [], configurable: true });
    fireEvent.change(input, { target: { files: [] } });
    expect(onUploadFiles).toHaveBeenCalledWith([]);
    expect(input.value).toBe('');
  });

  it('ssh: file-browser button is disabled until ready, then toggles; highlighted when open', () => {
    const onToggleFileBrowser = jest.fn();
    const props = {
      protocol: 'ssh' as const,
      readOnly: false,
      record: false,
      clipboard: '',
      onSendClipboard: noop,
      onCopyToLocal: noop,
      onUploadFiles: noop,
      onToggleFileBrowser,
    };
    const { getByTestId, rerender } = render(
      <RemoteDesktopToolbar {...props} fileBrowserReady={false} fileBrowserOpen={false} />,
    );
    // SFTP object not reported: disabled and no callback fired
    const disabledBtn = getByTestId('remote-fs-toggle') as HTMLButtonElement;
    expect(disabledBtn.disabled).toBe(true);
    fireEvent.click(disabledBtn);
    expect(onToggleFileBrowser).not.toHaveBeenCalled();

    // Ready: clickable; primary highlighting when open
    rerender(<RemoteDesktopToolbar {...props} fileBrowserReady fileBrowserOpen />);
    const readyBtn = getByTestId('remote-fs-toggle') as HTMLButtonElement;
    expect(readyBtn.disabled).toBe(false);
    expect(readyBtn.className).toContain('ant-btn-primary');
    fireEvent.click(readyBtn);
    expect(onToggleFileBrowser).toHaveBeenCalledTimes(1);
  });

  it('file-browser button renders only for SSH (vnc/rdp have no SFTP channel)', () => {
    for (const protocol of ['vnc', 'rdp'] as const) {
      const { queryByTestId } = render(
        <RemoteDesktopToolbar
          protocol={protocol}
          readOnly={false}
          record={false}
          clipboard=""
          onSendClipboard={noop}
          onCopyToLocal={noop}
          onUploadFiles={noop}
          fileBrowserReady
        />,
      );
      expect(queryByTestId('remote-fs-toggle')).toBeNull();
    }
  });
});

// ---------- Errors and degradation ----------
