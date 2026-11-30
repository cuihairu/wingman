/**
 * Remote file browser component tests (design §15, first SSH/SFTP tree version).
 *
 * The filesystem object is a structured fake (minimal types.ts surface); Guacamole mocks only
 * BlobWriter/Status (needed by upload). Covers: listing render and sorting, directory navigation
 * (enter/parent/breadcrumb), refresh, download, upload (success/failure/view-only hidden), and failure feedback.
 */
import { fireEvent, render, waitFor } from '@testing-library/react';
import React from 'react';
import Guacamole from 'guacamole-common-js';
import RemoteFileBrowser from './RemoteFileBrowser';
import { RTL_ASYNC_UTIL_TIMEOUT } from '@/testSupport/rtlWindow';
import type { RemoteFileEntry, RemoteFileSystemObject, RemoteStreamIn } from './types';

jest.mock('guacamole-common-js', () => ({
  __esModule: true,
  default: {
    BlobWriter: jest.fn().mockImplementation((stream: unknown) => ({
      sendBlob: jest.fn(),
      oncomplete: null,
      onerror: null,
      onprogress: null,
      stream,
    })),
    Status: { Code: { SUCCESS: 0x0000 } },
  },
}));

const MockedBlobWriter = Guacamole.BlobWriter as unknown as jest.Mock;

// Use the shared adaptive wait window (scales with CPU oversubscription, 5s when idle): a hardcoded timeout
// would bypass setupRTL global configuration and become the next false failure under load
const WAIT_TIMEOUT = RTL_ASYNC_UTIL_TIMEOUT;
const waitForUI: typeof waitFor = (callback, options) =>
  waitFor(callback, { timeout: WAIT_TIMEOUT, ...options });

/** Fake input stream (feeds directory bodies/file content; setter forwards closures, cannot snapshot refs) */
function fakeInputStream() {
  let blobHandler: (data: string) => void = () => {};
  let endHandler: () => void = () => {};
  const stream: RemoteStreamIn = {
    sendAck: jest.fn(),
    set onblob(fn: (d: string) => void) {
      blobHandler = fn;
    },
    get onblob() {
      return blobHandler;
    },
    set onend(fn: () => void) {
      endHandler = fn;
    },
    get onend() {
      return endHandler;
    },
  };
  return { stream, emitBlob: (d: string) => blobHandler(d), emitEnd: () => endHandler() };
}

const ENTRIES: RemoteFileEntry[] = [
  { name: 'zed.txt', directory: false, mimetype: 'text/plain', size: 2048 },
  { name: 'logs', directory: true, mimetype: '', size: 0 },
  { name: 'abc.txt', directory: false, mimetype: 'text/plain', size: 10 },
];

/** Fake fs: requestInputStream only records requests; tests reply with directory bodies as needed (path-aware) */
function fakeFs() {
  const requests: Array<{ name: string; cb: (s: RemoteStreamIn, m: string) => void }> = [];
  const fs: RemoteFileSystemObject = {
    index: 0,
    requestInputStream: jest.fn((name: string, cb: (s: RemoteStreamIn, m: string) => void) => {
      requests.push({ name, cb });
    }),
    createOutputStream: jest.fn(() => ({
      sendBlob: jest.fn(),
      sendEnd: jest.fn(),
      onack: undefined,
    })),
  };
  const reply = () => {
    const last = requests[requests.length - 1];
    const stream = fakeInputStream();
    last.cb(stream.stream, 'text/json');
    // Add one nested directory under /logs for multi-level navigation and mid-breadcrumb jumps
    const body =
      last.name === '/logs' ? [{ name: 'sub', directory: true, mimetype: '', size: 0 }] : ENTRIES;
    stream.emitBlob(btoa(JSON.stringify(body)));
    stream.emitEnd();
  };
  return { fs, requests, reply };
}

beforeEach(() => {
  // BlobWriter mock is module-level shared: clear results so results[0] in each test
  // consistently points to the writer created by this test
  MockedBlobWriter.mockClear();
});

describe('RemoteFileBrowser', () => {
  it('lists root on mount with directories first, names ascending, and human-readable sizes', async () => {
    const { fs, requests, reply } = fakeFs();
    const { getByText, findByText } = render(
      <RemoteFileBrowser fs={fs} readOnly={false} notify={jest.fn()} />,
    );
    expect(requests[0].name).toBe('/');
    reply();
    expect(await findByText('logs')).toBeTruthy();
    expect(getByText('2.0 KB')).toBeTruthy();
    // Row order: logs directory first, files sorted by name (guacd order is not guaranteed; sorting happens in the component)
    const order = Array.from(document.body.querySelectorAll('td'))
      .map((td) => td.textContent)
      .filter((t) => t === 'logs' || t === 'abc.txt' || t === 'zed.txt');
    expect(order).toEqual(['logs', 'abc.txt', 'zed.txt']);
  });

  it('enter a directory on click; parent and breadcrumb navigate back or jump', async () => {
    const { fs, requests, reply } = fakeFs();
    const { getByText, getByTitle, findByText } = render(
      <RemoteFileBrowser fs={fs} readOnly={false} notify={jest.fn()} />,
    );
    reply();
    // root → logs → logs/sub (two levels deep)
    fireEvent.click(await findByText('logs'));
    await waitForUI(() => expect(requests[1]?.name).toBe('/logs'));
    reply();
    fireEvent.click(await findByText('sub'));
    await waitForUI(() => expect(requests[2]?.name).toBe('/logs/sub'));
    reply();
    // Clicking the middle breadcrumb (logs is a link) returns to the parent directory
    fireEvent.click(getByText('logs'));
    await waitForUI(() => expect(requests[3]?.name).toBe('/logs'));
    reply();
    // Clicking the root breadcrumb returns to the root directory
    fireEvent.click(getByText('根目录')); // i18n-keep: root label from src/components/RemoteDesktop/RemoteFileBrowser.tsx
    await waitForUI(() => expect(requests[4]?.name).toBe('/'));
    reply();
    // Parent button: one click back to root after entering logs
    fireEvent.click(await findByText('logs'));
    await waitForUI(() => expect(requests[5]?.name).toBe('/logs'));
    reply();
    fireEvent.click(getByTitle('上一级')); // i18n-keep: button title from src/components/RemoteDesktop/RemoteFileBrowser.tsx
    await waitForUI(() => expect(requests[6]?.name).toBe('/'));
  });

  it('refresh button re-requests the current directory', async () => {
    const { fs, requests, reply } = fakeFs();
    const { getByText, findByText } = render(
      <RemoteFileBrowser fs={fs} readOnly={false} notify={jest.fn()} />,
    );
    reply();
    await findByText('logs');
    fireEvent.click(getByText('刷新')); // i18n-keep: button from src/components/RemoteDesktop/RemoteFileBrowser.tsx
    await waitForUI(() => expect(requests.length).toBe(2));
    expect(requests[1].name).toBe('/');
    reply();
  });

  it('download: aggregates the Blob, triggers a browser download, and notifies', async () => {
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
      const { fs, requests, reply } = fakeFs();
      const { findByTestId, findByText } = render(
        <RemoteFileBrowser fs={fs} readOnly={false} notify={notify} />,
      );
      reply();
      fireEvent.click(await findByTestId('remote-fs-download-zed.txt'));
      // Download request uses "current directory + filename"; reply with file content
      await waitForUI(() => expect(requests[1]?.name).toBe('/zed.txt'));
      const stream = fakeInputStream();
      requests[1].cb(stream.stream, 'text/plain');
      stream.emitBlob(btoa('file-data'));
      stream.emitEnd();

      await waitForUI(() => expect(clicks).toContain('zed.txt'));
      expect(urlMock.createObjectURL).toHaveBeenCalled();
      expect(notify).toHaveBeenCalledWith('success', '已下载 zed.txt'); // i18n-keep: notification from src/components/RemoteDesktop/RemoteFileBrowser.tsx
      expect(await findByText('2.0 KB')).toBeTruthy();
    } finally {
      createSpy.mockRestore();
    }
  });

  it('upload: puts the selected file into the current directory, notifies and refreshes on completion', async () => {
    const { fs, requests, reply } = fakeFs();
    const notify = jest.fn();
    const { getByText, findByTestId, findByText } = render(
      <RemoteFileBrowser fs={fs} readOnly={false} notify={notify} />,
    );
    reply();
    await findByText('logs');

    const input = (await findByTestId('remote-fs-upload-input')) as HTMLInputElement;
    const clickSpy = jest.spyOn(input, 'click');
    fireEvent.click(getByText('上传到当前目录')); // i18n-keep: button from src/components/RemoteDesktop/RemoteFileBrowser.tsx
    expect(clickSpy).toHaveBeenCalled();

    const file = new File(['up'], 'new.txt', { type: 'text/plain' });
    fireEvent.change(input, { target: { files: [file] } });
    await waitForUI(() =>
      expect(fs.createOutputStream).toHaveBeenCalledWith('text/plain', '/new.txt'),
    );
    const writer = MockedBlobWriter.mock.results[0].value;
    writer.oncomplete();
    await waitForUI(() => expect(notify).toHaveBeenCalledWith('success', 'new.txt 上传完成')); // i18n-keep: notification from src/components/RemoteDesktop/RemoteFileBrowser.tsx
    // Automatically refresh the current directory on completion
    await waitForUI(() => expect(requests.length).toBe(2));
    reply();
  });

  it('upload failure: reports only after one retry also fails, then still refreshes the list', async () => {
    const { fs, requests, reply } = fakeFs();
    const notify = jest.fn();
    const { findByTestId, findByText } = render(
      <RemoteFileBrowser fs={fs} readOnly={false} notify={notify} />,
    );
    reply();
    await findByText('logs');
    const input = (await findByTestId('remote-fs-upload-input')) as HTMLInputElement;
    const file = new File(['x'], 'bad.bin', { type: '' });
    fireEvent.change(input, { target: { files: [file] } });
    await waitForUI(() => expect(MockedBlobWriter).toHaveBeenCalledTimes(1));
    MockedBlobWriter.mock.results[0].value.onerror();
    // Bounded retry: one automatic retry after the first failure (second put)
    await waitForUI(() => expect(MockedBlobWriter).toHaveBeenCalledTimes(2));
    MockedBlobWriter.mock.results[1].value.onerror();
    await waitForUI(() =>
      expect(notify).toHaveBeenCalledWith('error', 'bad.bin 上传失败（本地读取失败）'), // i18n-keep: error from src/components/RemoteDesktop/filesystem.ts
    );
    // Errors do not stop the flow: the list is still refetched
    await waitForUI(() => expect(requests.length).toBe(2));
    reply();
  });

  it('download succeeds after a retry: success notification and audit reports attempts=2', async () => {
    const urlMock = { createObjectURL: jest.fn(() => 'blob:mock'), revokeObjectURL: jest.fn() };
    Object.assign(URL, urlMock);
    const audit = jest.fn();
    let calls = 0;
    const fs: RemoteFileSystemObject = {
      index: 0,
      requestInputStream: jest.fn((name: string, cb: (s: RemoteStreamIn, m: string) => void) => {
        calls += 1;
        if (calls === 1) {
          // First call lists the root and renders the download controls
          const stream = fakeInputStream();
          cb(stream.stream, 'text/json');
          stream.emitBlob(btoa(JSON.stringify(ENTRIES)));
          stream.emitEnd();
          return;
        }
        if (calls === 2) {
          throw new Error('sftp hiccup'); // first download attempt fails
        }
        // Retry: replay the file stream normally
        const stream = fakeInputStream();
        cb(stream.stream, 'text/plain');
        stream.emitBlob(btoa('data'));
        stream.emitEnd();
      }),
      createOutputStream: jest.fn(),
    };
    const notify = jest.fn();
    const { findByTestId } = render(
      <RemoteFileBrowser fs={fs} readOnly={false} notify={notify} audit={audit} />,
    );
    fireEvent.click(await findByTestId('remote-fs-download-zed.txt'));
    await waitForUI(() => expect(notify).toHaveBeenCalledWith('success', '已下载 zed.txt')); // i18n-keep: notification from src/components/RemoteDesktop/RemoteFileBrowser.tsx
    expect(audit).toHaveBeenCalledWith(
      expect.objectContaining({ action: 'download', path: '/zed.txt', result: 'ok', attempts: 2 }),
    );
  });

  it('successful download invokes the audit callback (path/size/attempts); failure reports error', async () => {
    const urlMock = { createObjectURL: jest.fn(() => 'blob:mock'), revokeObjectURL: jest.fn() };
    Object.assign(URL, urlMock);
    const audit = jest.fn();
    const notify = jest.fn();
    const { fs, requests, reply } = fakeFs();
    const { findByTestId, unmount } = render(
      <RemoteFileBrowser fs={fs} readOnly={false} notify={notify} audit={audit} />,
    );
    reply();
    fireEvent.click(await findByTestId('remote-fs-download-zed.txt'));
    await waitForUI(() => expect(requests[1]?.name).toBe('/zed.txt'));
    const stream = fakeInputStream();
    requests[1].cb(stream.stream, 'text/plain');
    stream.emitBlob(btoa('file-data'));
    stream.emitEnd();
    await waitForUI(() => expect(audit).toHaveBeenCalledTimes(1));
    expect(audit).toHaveBeenCalledWith({
      action: 'download',
      path: '/zed.txt',
      result: 'ok',
      sizeBytes: 9,
      attempts: 1,
    });
    unmount();

    // Failure (retries exhausted): result=fail plus an error message
    const audit2 = jest.fn();
    let calls = 0;
    const fs2: RemoteFileSystemObject = {
      index: 0,
      requestInputStream: jest.fn((_n: string, _cb: (s: RemoteStreamIn, m: string) => void) => {
        calls += 1;
        if (calls === 1) {
          const stream = fakeInputStream();
          _cb(stream.stream, 'text/json');
          stream.emitBlob(btoa(JSON.stringify(ENTRIES)));
          stream.emitEnd();
          return;
        }
        throw new Error('sftp gone');
      }),
      createOutputStream: jest.fn(),
    };
    const { findByTestId: findByTestId2 } = render(
      <RemoteFileBrowser fs={fs2} readOnly={false} notify={notify} audit={audit2} />,
    );
    fireEvent.click(await findByTestId2('remote-fs-download-zed.txt'));
    await waitForUI(() => expect(notify).toHaveBeenCalledWith('error', 'sftp gone'));
    await waitForUI(() => expect(audit2).toHaveBeenCalledTimes(1));
    expect(audit2).toHaveBeenCalledWith({
      action: 'download',
      path: '/zed.txt',
      result: 'fail',
      sizeBytes: 2048,
      error: 'sftp gone',
    });
  });

  it('successful upload invokes the audit callback; browser works without audit', async () => {
    const { fs, requests, reply } = fakeFs();
    const audit = jest.fn();
    const notify = jest.fn();
    const { getByText, findByTestId, findByText } = render(
      <RemoteFileBrowser fs={fs} readOnly={false} notify={notify} audit={audit} />,
    );
    reply();
    await findByText('logs');
    const input = (await findByTestId('remote-fs-upload-input')) as HTMLInputElement;
    const file = new File(['up'], 'new.txt', { type: 'text/plain' });
    fireEvent.change(input, { target: { files: [file] } });
    await waitForUI(() => expect(fs.createOutputStream).toHaveBeenCalled());
    MockedBlobWriter.mock.results[0].value.oncomplete();
    await waitForUI(() => expect(notify).toHaveBeenCalledWith('success', 'new.txt 上传完成')); // i18n-keep: notification from src/components/RemoteDesktop/RemoteFileBrowser.tsx
    expect(audit).toHaveBeenCalledWith({
      action: 'upload',
      path: '/new.txt',
      result: 'ok',
      sizeBytes: 2,
      attempts: 1,
    });
    await waitForUI(() => expect(requests.length).toBe(2));
    reply();
  });

  it('client-side pagination: appears above pageSize and is hidden for short lists', async () => {
    const { fs, reply } = fakeFs();
    const view1 = render(
      <RemoteFileBrowser fs={fs} readOnly={false} notify={jest.fn()} pageSize={2} />,
    );
    reply();
    expect(await view1.findByText('logs')).toBeTruthy();
    // Page 1 after sorting: logs, abc.txt; zed.txt is on page 2
    expect(view1.queryByText('zed.txt')).toBeNull();
    expect(view1.getByText('共 3 项')).toBeTruthy(); // i18n-keep: pagination text from src/components/RemoteDesktop/RemoteFileBrowser.tsx
    fireEvent.click(view1.getByTitle('2'));
    expect(await view1.findByText('zed.txt')).toBeTruthy();
    view1.unmount();

    // Default pageSize=50: three items show no pagination (separate mount to avoid tree confusion)
    const { fs: fs2, reply: reply2 } = fakeFs();
    const view2 = render(<RemoteFileBrowser fs={fs2} readOnly={false} notify={jest.fn()} />);
    reply2();
    await view2.findByText('logs');
    expect(view2.queryByTitle('2')).toBeNull();
  });

  it('transfer progress: shows while chunks arrive and clears on completion or failure', async () => {
    const urlMock = { createObjectURL: jest.fn(() => 'blob:mock'), revokeObjectURL: jest.fn() };
    Object.assign(URL, urlMock);
    const { fs, requests, reply } = fakeFs();
    const { getByTestId, findByTestId, queryByTestId } = render(
      <RemoteFileBrowser fs={fs} readOnly={false} notify={jest.fn()} />,
    );
    reply();
    fireEvent.click(await findByTestId('remote-fs-download-zed.txt'));
    await waitForUI(() => expect(requests[1]?.name).toBe('/zed.txt'));
    const stream = fakeInputStream();
    requests[1].cb(stream.stream, 'text/plain');
    // First chunk (1024/2048 = 50%): progress area appears and stays until completion
    stream.emitBlob(btoa('x'.repeat(1024)));
    await waitForUI(() => expect(getByTestId('remote-fs-transfers')).toBeTruthy());
    expect(getByTestId('remote-fs-progress-download:zed.txt')).toBeTruthy();
    // Progress clears after completion
    stream.emitBlob(btoa('y'.repeat(1024)));
    stream.emitEnd();
    await waitForUI(() => expect(queryByTestId('remote-fs-transfers')).toBeNull());
  });

  it('view-only mode: no upload controls (browsing and download unaffected)', async () => {
    const { fs, reply } = fakeFs();
    const { queryByText, queryByTestId, findByText, findByTestId } = render(
      <RemoteFileBrowser fs={fs} readOnly notify={jest.fn()} />,
    );
    reply();
    await findByText('logs');
    expect(queryByText('上传到当前目录')).toBeNull(); // i18n-keep: button from src/components/RemoteDesktop/RemoteFileBrowser.tsx
    expect(queryByTestId('remote-fs-upload-input')).toBeNull();
    // Download controls remain
    expect(await findByTestId('remote-fs-download-zed.txt')).toBeTruthy();
  });

  it('directory listing failure: notifies an error without crashing', async () => {
    const fs: RemoteFileSystemObject = {
      index: 0,
      requestInputStream: jest.fn((_name: string, cb: (s: RemoteStreamIn, m: string) => void) => {
        const stream = fakeInputStream();
        cb(stream.stream, 'text/json');
        stream.emitBlob(btoa('broken'));
        stream.emitEnd();
      }),
      createOutputStream: jest.fn(),
    };
    const notify = jest.fn();
    const { findByTestId } = render(<RemoteFileBrowser fs={fs} readOnly={false} notify={notify} />);
    await findByTestId('remote-file-browser');
    await waitForUI(() =>
      expect(notify).toHaveBeenCalledWith('error', '目录内容解析失败（非 JSON）'), // i18n-keep: error from src/components/RemoteDesktop/filesystem.ts
    );
  });

  it('canceling selection (empty files) does not start an upload', async () => {
    const { fs, requests, reply } = fakeFs();
    const notify = jest.fn();
    const { findByTestId } = render(<RemoteFileBrowser fs={fs} readOnly={false} notify={notify} />);
    reply();
    const input = (await findByTestId('remote-fs-upload-input')) as HTMLInputElement;
    fireEvent.change(input, { target: { files: [] } });
    expect(fs.createOutputStream).not.toHaveBeenCalled();
    expect(requests.length).toBe(1);
  });

  // A synchronous throw inside the Promise executor rejects the promise with that value.
  // For non-Error values the component must use the fallback text instead of rendering "undefined".
  function blowingFs(blow: () => unknown) {
    let calls = 0;
    const fs: RemoteFileSystemObject = {
      index: 0,
      requestInputStream: jest.fn((name: string, cb: (s: RemoteStreamIn, m: string) => void) => {
        calls += 1;
        if (calls === 1) {
          // First call (root listing) replies normally so the list renders
          const stream = fakeInputStream();
          cb(stream.stream, 'text/json');
          stream.emitBlob(
            btoa(
              JSON.stringify([{ name: 'x', directory: false, mimetype: 'text/plain', size: 1 }]),
            ),
          );
          stream.emitEnd();
          return;
        }
        throw blow();
      }),
      createOutputStream: jest.fn(),
    };
    return fs;
  }

  it('non-Error throw from listing → fallback text', async () => {
    const notify = jest.fn();
    const fs: RemoteFileSystemObject = {
      index: 0,
      requestInputStream: jest.fn(() => {
        throw 'raw'; // deliberately non-Error to exercise the fallback
      }),
      createOutputStream: jest.fn(),
    };
    const { findByTestId } = render(<RemoteFileBrowser fs={fs} readOnly={false} notify={notify} />);
    await findByTestId('remote-file-browser');
    await waitForUI(() => expect(notify).toHaveBeenCalledWith('error', '目录读取失败')); // i18n-keep: error from src/components/RemoteDesktop/RemoteFileBrowser.tsx
  });

  it('synchronous non-Error throw from upload stream creation → fallback text', async () => {
    const notify = jest.fn();
    // First listing replies normally (to render the upload control); createOutputStream throws synchronously
    let listed = false;
    const fs: RemoteFileSystemObject = {
      index: 0,
      requestInputStream: jest.fn((_name: string, cb: (s: RemoteStreamIn, m: string) => void) => {
        if (listed) {
          return;
        }
        listed = true;
        const stream = fakeInputStream();
        cb(stream.stream, 'text/json');
        stream.emitBlob(btoa(JSON.stringify(ENTRIES)));
        stream.emitEnd();
      }),
      createOutputStream: jest.fn(() => {
        throw 'raw'; // deliberately non-Error: uploadRemoteFile's executor throws → reject
      }),
    };
    const { findByTestId, findByText } = render(
      <RemoteFileBrowser fs={fs} readOnly={false} notify={notify} />,
    );
    await findByText('logs');
    const input = (await findByTestId('remote-fs-upload-input')) as HTMLInputElement;
    fireEvent.change(input, { target: { files: [new File(['x'], 'f.bin', { type: '' })] } });
    await waitForUI(() => expect(notify).toHaveBeenCalledWith('error', 'f.bin 上传失败')); // i18n-keep: error from src/components/RemoteDesktop/filesystem.ts
    // List still refreshes after the error (this requestInputStream does not reply; loading may remain)
  });

  it('download throwing Error vs non-Error → respective messages', async () => {
    const notify = jest.fn();
    // Case 0: Error instance → message passes through
    const { findByTestId, unmount } = render(
      <RemoteFileBrowser
        fs={blowingFs(() => new Error('sftp gone'))}
        readOnly={false}
        notify={notify}
      />,
    );
    fireEvent.click(await findByTestId('remote-fs-download-x'));
    await waitForUI(() => expect(notify).toHaveBeenCalledWith('error', 'sftp gone'));
    unmount();

    // Case 1: non-Error value → entry-name fallback message
    const notify2 = jest.fn();
    const { findByTestId: findByTestId2 } = render(
      <RemoteFileBrowser fs={blowingFs(() => 'raw')} readOnly={false} notify={notify2} />,
    );
    fireEvent.click(await findByTestId2('remote-fs-download-x'));
    await waitForUI(() => expect(notify2).toHaveBeenCalledWith('error', 'x 下载失败')); // i18n-keep: error from src/components/RemoteDesktop/RemoteFileBrowser.tsx
  });
});
