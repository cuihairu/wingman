/**
 * Remote filesystem helper tests (design §15 SSH/SFTP tree, 2nd edition with progress/retry/guardrails).
 *
 * guacamole-common-js is fully mocked (same factory as index.test.tsx); the filesystem
 * object is faked directly using the structured minimal surface from types.ts -- no
 * Guacamole classes touched. Invariants locked down for protocol orchestration:
 *   1. Every blob must be acked (no ack -> guacd stops sending);
 *   2. Directory bodies are UTF-8 JSON arrays (guacd SFTP contract); bad payloads fail explicitly;
 *   3. Uploads go through createOutputStream (put) with a manual sendEnd after BlobWriter completes;
 *   4. Upload failure must be detected from onack (error ack) -- 1.5.0 silently stops sending on
 *      an error ack without throwing (onerror only fires on local read failures), and the Promise
 *      must never hang on failure;
 *   5. A watchdog backstops protocol silence; retries back off in order and report actual attempts.
 */
import Guacamole from 'guacamole-common-js';
import {
  downloadRemoteFile,
  formatRemoteSize,
  joinRemotePath,
  listRemoteDirectory,
  remoteBaseName,
  uploadRemoteFile,
  withRetry,
} from './filesystem';
import type { RemoteFileSystemObject, RemoteStreamIn } from './types';

jest.mock('guacamole-common-js', () => ({
  __esModule: true,
  default: {
    BlobWriter: jest.fn().mockImplementation((stream: unknown) => ({
      sendBlob: jest.fn(),
      oncomplete: null,
      onerror: null,
      onprogress: null,
      onack: null,
      stream,
    })),
    Status: { Code: { SUCCESS: 0x0000, UNSUPPORTED: 0x0100 } },
  },
}));

const MockedBlobWriter = Guacamole.BlobWriter as unknown as jest.Mock;

beforeEach(() => {
  MockedBlobWriter.mockClear();
});

/** Fake input stream: captures registered onblob/onend handlers for chunk-by-chunk feeding (setters forward closures) */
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
  return {
    stream,
    emitBlob: (d: string) => blobHandler(d),
    emitEnd: () => endHandler(),
  };
}

/** Fake filesystem object: records requestInputStream/createOutputStream calls */
function fakeFs() {
  const requests: Array<{ name: string; cb: (stream: RemoteStreamIn, mimetype: string) => void }> =
    [];
  const puts: Array<{ mimetype: string; name: string; stream: unknown }> = [];
  const fs: RemoteFileSystemObject = {
    index: 0,
    requestInputStream: jest.fn(
      (name: string, cb: (stream: RemoteStreamIn, mimetype: string) => void) => {
        requests.push({ name, cb });
      },
    ),
    createOutputStream: jest.fn((mimetype: string, name: string) => {
      const stream = { sendBlob: jest.fn(), sendEnd: jest.fn(), onack: undefined };
      puts.push({ mimetype, name, stream });
      return stream;
    }),
  };
  return { fs, requests, puts };
}

describe('path helpers', () => {
  it('joinRemotePath: no double slash at root, trailing slash normalized', () => {
    expect(joinRemotePath('/', 'a.txt')).toBe('/a.txt');
    expect(joinRemotePath('/home', 'u')).toBe('/home/u');
    expect(joinRemotePath('/home/', 'u')).toBe('/home/u');
    expect(joinRemotePath('/', 'a/b')).toBe('/a/b');
  });

  it('remoteBaseName: last path segment, empty string at root', () => {
    expect(remoteBaseName('/home/u/report.txt')).toBe('report.txt');
    expect(remoteBaseName('report.txt')).toBe('report.txt');
    expect(remoteBaseName('/')).toBe('');
    expect(remoteBaseName('/home/')).toBe('home');
  });
});

describe('formatRemoteSize', () => {
  it('non-positive and non-finite values show the placeholder', () => {
    expect(formatRemoteSize(0)).toBe('-');
    expect(formatRemoteSize(-5)).toBe('-');
    expect(formatRemoteSize(Number.NaN)).toBe('-');
  });
  it('B/KB/MB carry and rounding', () => {
    expect(formatRemoteSize(512)).toBe('512 B');
    expect(formatRemoteSize(1500)).toBe('1.5 KB');
    expect(formatRemoteSize(512000)).toBe('500 KB'); // >=100 rounds to integer
    expect(formatRemoteSize(1048576)).toBe('1.0 MB');
    expect(formatRemoteSize(5 * 1024 ** 4)).toBe('5.0 TB'); // TB is the cap, no further carry
  });
});

describe('listRemoteDirectory', () => {
  it('directory body chunks are aggregated into entries with per-chunk ack', async () => {
    const { fs, requests } = fakeFs();
    const pending = listRemoteDirectory(fs, '/');
    const stream = fakeInputStream();
    requests[0].cb(stream.stream, 'text/json');

    // Split the directory body into three chunks (JSON arrives across blobs): the aggregate must be parseable
    stream.emitBlob(btoa('[{"name":"a","directory":true,"mimetype":"","size":0},'));
    stream.emitBlob(btoa('{"name":"b.txt","directory":false,"mimetype":"text/plain","size":3}'));
    stream.emitBlob(btoa(']'));
    stream.emitEnd();

    await expect(pending).resolves.toEqual([
      { name: 'a', directory: true, mimetype: '', size: 0 },
      { name: 'b.txt', directory: false, mimetype: 'text/plain', size: 3 },
    ]);
    expect(stream.stream.sendAck).toHaveBeenCalledTimes(3);
    expect(fs.requestInputStream).toHaveBeenCalledWith('/', expect.any(Function));
  });

  it('rejects a directory body that is not JSON', async () => {
    const { fs, requests } = fakeFs();
    const pending = listRemoteDirectory(fs, '/x');
    const stream = fakeInputStream();
    requests[0].cb(stream.stream, 'text/json');
    stream.emitBlob(btoa('not json'));
    stream.emitEnd();
    await expect(pending).rejects.toThrow('目录内容解析失败'); // i18n-keep: error from src/components/RemoteDesktop/filesystem.ts
  });

  it('rejects a valid JSON directory body that is not an array', async () => {
    const { fs, requests } = fakeFs();
    const pending = listRemoteDirectory(fs, '/x');
    const stream = fakeInputStream();
    requests[0].cb(stream.stream, 'text/json');
    stream.emitBlob(btoa('{"name":"a"}'));
    stream.emitEnd();
    await expect(pending).rejects.toThrow('非数组'); // i18n-keep: error from src/components/RemoteDesktop/filesystem.ts
  });

  it('large-directory guardrail: rejects over the limit and stops acking (flow control halts guacd)', async () => {
    const { fs, requests } = fakeFs();
    const pending = listRemoteDirectory(fs, '/huge', { maxBytes: 16 });
    const stream = fakeInputStream();
    requests[0].cb(stream.stream, 'text/json');
    stream.emitBlob(btoa('{"name":"a"}')); // 14 bytes, under the limit -> ack
    stream.emitBlob(btoa('{"name":"bbbbbb"}')); // cumulative over the limit -> reject without ack
    await expect(pending).rejects.toThrow('目录内容过大'); // i18n-keep: error from src/components/RemoteDesktop/filesystem.ts
    expect(stream.stream.sendAck).toHaveBeenCalledTimes(1);
    // A late end does not change the already rejected result
    stream.emitEnd();
    await expect(pending).rejects.toThrow('目录内容过大'); // i18n-keep: error from src/components/RemoteDesktop/filesystem.ts
  });
});

describe('downloadRemoteFile', () => {
  it('aggregates bytes into a Blob and uses the last path segment as filename', async () => {
    const { fs, requests } = fakeFs();
    const pending = downloadRemoteFile(fs, '/home/u/dump.bin');
    const stream = fakeInputStream();
    requests[0].cb(stream.stream, 'application/octet-stream');

    stream.emitBlob(btoa('AB')); // 65,66
    stream.emitEnd();

    const { filename, blob } = await pending;
    expect(filename).toBe('dump.bin');
    expect(blob.type).toBe('application/octet-stream');
    expect(blob.size).toBe(2);
  });

  it('falls back to application/octet-stream when mimetype is absent and to a fixed name for an empty path', async () => {
    const { fs, requests } = fakeFs();
    const pending = downloadRemoteFile(fs, '/');
    const stream = fakeInputStream();
    requests[0].cb(stream.stream, '');
    stream.emitEnd();
    const { filename, blob } = await pending;
    expect(filename).toBe('remote-file');
    expect(blob.type).toBe('application/octet-stream');
  });

  it('reports received-byte progress per chunk', async () => {
    const { fs, requests } = fakeFs();
    const onProgress = jest.fn();
    const pending = downloadRemoteFile(fs, '/a.bin', { onProgress });
    const stream = fakeInputStream();
    requests[0].cb(stream.stream, 'application/octet-stream');
    stream.emitBlob(btoa('AB')); // 2 bytes
    stream.emitBlob(btoa('CD')); // 4 bytes total
    stream.emitEnd();
    await pending;
    expect(onProgress).toHaveBeenNthCalledWith(1, 2);
    expect(onProgress).toHaveBeenNthCalledWith(2, 4);
  });

  it('download watchdog: rejects on a stall (caller may retry)', async () => {
    const { fs, requests } = fakeFs();
    const pending = downloadRemoteFile(fs, '/stall.bin', { stallTimeoutMs: 20 });
    const stream = fakeInputStream();
    requests[0].cb(stream.stream, 'application/octet-stream');
    await expect(pending).rejects.toThrow('下载超时'); // i18n-keep: error from src/components/RemoteDesktop/filesystem.ts
  });
});

describe('uploadRemoteFile', () => {
  it('puts to the directory + filename path and sends sendEnd manually after BlobWriter completes', async () => {
    const { fs, puts } = fakeFs();
    const file = new File(['hello'], 'a.txt', { type: 'text/plain' });
    const pending = uploadRemoteFile(fs, file, '/home/u');

    expect(fs.createOutputStream).toHaveBeenCalledWith('text/plain', '/home/u/a.txt');
    const writer = MockedBlobWriter.mock.results[0].value;
    writer.oncomplete();
    await expect(pending).resolves.toBeUndefined();
    expect((puts[0].stream as { sendEnd: jest.Mock }).sendEnd).toHaveBeenCalledTimes(1);
    expect(writer.sendBlob).toHaveBeenCalledWith(file);
  });

  it('rejects when BlobWriter errors (error text includes the filename)', async () => {
    const { fs } = fakeFs();
    const file = new File(['x'], 'bad.bin', { type: '' });
    const pending = uploadRemoteFile(fs, file, '/');
    const writer = MockedBlobWriter.mock.results[0].value;
    writer.onerror();
    await expect(pending).rejects.toThrow('bad.bin 上传失败'); // i18n-keep: error from src/components/RemoteDesktop/filesystem.ts
    // mimetype fallback
    expect(fs.createOutputStream).toHaveBeenCalledWith('application/octet-stream', '/bad.bin');
  });

  it('an error ack must settle the Promise (1.5.0 stops without throwing; failure is detected from onack)', async () => {
    const { fs } = fakeFs();
    const file = new File(['hello'], 'denied.bin', { type: 'text/plain' });
    const pending = uploadRemoteFile(fs, file, '/');
    const writer = MockedBlobWriter.mock.results[0].value;
    writer.onack({ code: 0x0200, message: 'server refused' });
    await expect(pending).rejects.toThrow('denied.bin 上传失败（协议错误码 0x200）'); // i18n-keep: error from src/components/RemoteDesktop/filesystem.ts
  });

  it('onprogress reports progress per ack (offset and total file bytes)', async () => {
    const { fs } = fakeFs();
    const file = new File(['hello'], 'up.txt', { type: 'text/plain' });
    const onProgress = jest.fn();
    const pending = uploadRemoteFile(fs, file, '/', { onProgress });
    const writer = MockedBlobWriter.mock.results[0].value;
    writer.onprogress(new Blob(), 3);
    writer.onprogress(new Blob(), 5);
    expect(onProgress).toHaveBeenNthCalledWith(1, 3, 5);
    expect(onProgress).toHaveBeenNthCalledWith(2, 5, 5);
    writer.oncomplete();
    await expect(pending).resolves.toBeUndefined();
  });

  it('upload watchdog: rejects as a backstop when no progress ack arrives', async () => {
    const { fs } = fakeFs();
    const file = new File(['x'], 'slow.bin', { type: '' });
    const pending = uploadRemoteFile(fs, file, '/', { stallTimeoutMs: 20 });
    await expect(pending).rejects.toThrow('上传超时'); // i18n-keep: error from src/components/RemoteDesktop/filesystem.ts
  });

  it('watchdog can be disabled (stallTimeoutMs=0) and stops timing after settling', async () => {
    const { fs } = fakeFs();
    const file = new File(['x'], 'calm.bin', { type: '' });
    const pending = uploadRemoteFile(fs, file, '/', { stallTimeoutMs: 0 });
    const writer = MockedBlobWriter.mock.results[0].value;
    writer.oncomplete();
    await expect(pending).resolves.toBeUndefined();
    // A late error ack does not change the settled result (settle-once)
    writer.onack({ code: 0x0200, message: 'late' });
    await expect(pending).resolves.toBeUndefined();
  });
});

describe('withRetry', () => {
  it('no retry on first success, attempts=1', async () => {
    const op = jest.fn().mockResolvedValue('ok');
    await expect(withRetry(op)).resolves.toEqual({ value: 'ok', attempts: 1 });
    expect(op).toHaveBeenCalledTimes(1);
  });

  it('retries with sequential backoff after failure and reports actual attempts', async () => {
    const sleeps: number[] = [];
    const op = jest.fn().mockRejectedValueOnce(new Error('boom')).mockResolvedValueOnce('fine');
    const result = await withRetry(op, {
      attempts: 3,
      baseDelayMs: 100,
      sleep: async (ms) => {
        sleeps.push(ms);
      },
    });
    expect(result).toEqual({ value: 'fine', attempts: 2 });
    expect(sleeps).toEqual([100]);
    expect(op).toHaveBeenCalledTimes(2);
  });

  it('throws the last error when all attempts fail', async () => {
    const op = jest.fn().mockRejectedValue(new Error('still down'));
    await expect(withRetry(op, { attempts: 3, sleep: async () => undefined })).rejects.toThrow(
      'still down',
    );
    expect(op).toHaveBeenCalledTimes(3);
  });

  it('normalizes attempts (0/negative tries at least once)', async () => {
    const op = jest.fn().mockResolvedValue('v');
    await expect(withRetry(op, { attempts: 0 })).resolves.toEqual({ value: 'v', attempts: 1 });
  });
});
