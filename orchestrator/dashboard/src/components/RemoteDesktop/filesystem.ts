/**
 * Remote filesystem operation helpers (shared module, design §15 SSH/SFTP tree v1).
 *
 * All communication with guacd goes through the Guacamole object stream
 * protocol (get/put); the gateway is a pure pass-through. This is the only
 * protocol orchestration point on the browser side, and cockpit reuses the
 * same copy (§7 item 3: never duplicate/branch protocol details). Wire
 * protocol 1.5.x has no delete/rename instruction, so only list/download/
 * upload are available (see the RemoteFileSystemObject note in types.ts).
 *
 * Ack discipline matches clipboard/file download: every blob must be acked
 * or guacd stops sending.
 */
import Guacamole from 'guacamole-common-js';
import type { OutputStream } from 'guacamole-common-js';
import { guacDecodeBase64, guacDecodeBase64ToBytes } from './base64';
import type { RemoteFileEntry, RemoteFileSystemObject } from './types';

/** Join an absolute path inside an object (no double slash at the root). */
export function joinRemotePath(directory: string, name: string): string {
  const dir = directory.endsWith('/') && directory !== '/' ? directory.slice(0, -1) : directory;
  return dir === '/' ? `/${name}` : `${dir}/${name}`;
}

/** Take the last path segment as the filename (name used when downloading). */
export function remoteBaseName(path: string): string {
  const trimmed = path.endsWith('/') && path !== '/' ? path.slice(0, -1) : path;
  const idx = trimmed.lastIndexOf('/');
  return idx >= 0 ? trimmed.slice(idx + 1) : trimmed;
}

/**
 * Progress callback: current = bytes transferred; total = bytes when known
 * (on the download side the caller fills it from entry.size).
 */
export type RemoteProgressCallback = (current: number, total?: number) => void;

/**
 * Guardrail for large listings (decoded character count): a bad directory
 * cannot exhaust memory — on limit we stop acking, so flow control halts it.
 */
export const DEFAULT_LIST_MAX_BYTES = 8 * 1024 * 1024;

/**
 * List a directory: request an input stream with name = directory path; the
 * body is a UTF-8 JSON array ([{name, directory, mimetype, size}], the guacd
 * SFTP contract). A single get returns the whole directory body in the
 * protocol (no server-side pagination); paging is a browser UI concern. Only
 * a size guard is applied here (maxBytes: reject and stop acking on overflow —
 * guacd stops sending per the ack discipline).
 */
export async function listRemoteDirectory(
  fs: RemoteFileSystemObject,
  path: string,
  opts: { maxBytes?: number } = {},
): Promise<RemoteFileEntry[]> {
  const maxBytes = opts.maxBytes ?? DEFAULT_LIST_MAX_BYTES;
  return new Promise<RemoteFileEntry[]>((resolve, reject) => {
    fs.requestInputStream(path, (stream) => {
      let text = '';
      let settled = false;
      stream.onblob = (data) => {
        text += guacDecodeBase64(data);
        if (text.length > maxBytes) {
          if (!settled) {
            settled = true;
            reject(new Error('目录内容过大（超过安全上限）')); // i18n-keep
          }
          return; // No ack → guacd stops sending (flow control), memory stops growing
        }
        stream.sendAck('ok', Guacamole.Status.Code.SUCCESS);
      };
      stream.onend = () => {
        if (settled) {
          return;
        }
        settled = true;
        try {
          const parsed: unknown = JSON.parse(text);
          if (!Array.isArray(parsed)) {
            reject(new Error('目录内容格式异常（非数组）')); // i18n-keep
            return;
          }
          resolve(parsed as RemoteFileEntry[]);
        } catch {
          reject(new Error('目录内容解析失败（非 JSON）')); // i18n-keep
        }
      };
    });
  });
}

/**
 * Download a file: request an input stream with name = file path, aggregate
 * it into a Blob, and report progress per chunk. The download side has no
 * error ack to inspect (common-js handles acks on the input side), so failure
 * detection relies on a no-progress watchdog (stallTimeoutMs, default 60s, 0
 * disables) — a stall rejects, and the caller may retry.
 */
export async function downloadRemoteFile(
  fs: RemoteFileSystemObject,
  path: string,
  opts: { onProgress?: RemoteProgressCallback; stallTimeoutMs?: number } = {},
): Promise<{ filename: string; blob: Blob }> {
  return new Promise<{ filename: string; blob: Blob }>((resolve, reject) => {
    fs.requestInputStream(path, (stream, mimetype) => {
      const chunks: BlobPart[] = [];
      let received = 0;
      let settled = false;
      let timer: ReturnType<typeof setTimeout> | null = null;
      const settle = (ok: boolean, err?: Error) => {
        if (settled) {
          return;
        }
        settled = true;
        if (timer) {
          clearTimeout(timer);
          timer = null;
        }
        if (ok) {
          resolve({
            filename: remoteBaseName(path) || 'remote-file',
            blob: new Blob(chunks, { type: mimetype || 'application/octet-stream' }),
          });
        } else {
          reject(err ?? new Error('下载失败')); // i18n-keep
        }
      };
      const stallMs = opts.stallTimeoutMs ?? 60_000;
      const arm = () => {
        if (stallMs <= 0) {
          return;
        }
        if (timer) {
          clearTimeout(timer);
        }
        timer = setTimeout(() => {
          settle(false, new Error(`下载超时（${Math.round(stallMs / 1000)} 秒无进展回应）`)); // i18n-keep
        }, stallMs);
      };

      stream.onblob = (data) => {
        const bytes = guacDecodeBase64ToBytes(data);
        chunks.push(bytes);
        received += bytes.byteLength;
        stream.sendAck('ok', Guacamole.Status.Code.SUCCESS);
        opts.onProgress?.(received);
        arm();
      };
      stream.onend = () => settle(true);
      arm();
    });
  });
}

/**
 * Upload a file into the given directory (createOutputStream → put, writing
 * to the same-named path inside that directory). BlobWriter chunks it; the
 * completion callback sends sendEnd manually (1.5.0 BlobWriter has no
 * sendFile).
 *
 * Failure detection: in 1.5.0 an error ack only stops sending without
 * reporting (onerror fires only on local file-read failure, verified against
 * dist/esm), so failure must be detected from onack (status.code !== 0); on
 * top of that, a no-progress watchdog (stallTimeoutMs, default 60s, 0
 * disables) backstops protocol silence.
 */
export async function uploadRemoteFile(
  fs: RemoteFileSystemObject,
  file: File,
  directory: string,
  opts: { onProgress?: RemoteProgressCallback; stallTimeoutMs?: number } = {},
): Promise<void> {
  return new Promise<void>((resolve, reject) => {
    const stream = fs.createOutputStream(
      file.type || 'application/octet-stream',
      joinRemotePath(directory, file.name),
    );
    // Structurally RemoteStreamOut differs from a real OutputStream only by
    // the index metadata; BlobWriter only passes sendBlob/sendEnd through
    // (never reads index), so collapse the cast here.
    const writer = new Guacamole.BlobWriter(stream as unknown as OutputStream);

    let settled = false;
    let timer: ReturnType<typeof setTimeout> | null = null;
    const settle = (ok: boolean, err?: Error) => {
      if (settled) {
        return;
      }
      settled = true;
      if (timer) {
        clearTimeout(timer);
        timer = null;
      }
      if (ok) {
        resolve();
      } else {
        reject(err ?? new Error(`${file.name} 上传失败`)); // i18n-keep
      }
    };
    // The watchdog measures "time without progress", not total time: every
    // ack/progress advance resets it, so large transfers are not bound by a
    // total-duration limit
    const stallMs = opts.stallTimeoutMs ?? 60_000;
    const arm = () => {
      if (stallMs <= 0) {
        return;
      }
      if (timer) {
        clearTimeout(timer);
      }
      timer = setTimeout(() => {
        settle(
          false,
          new Error(`${file.name} 上传超时（${Math.round(stallMs / 1000)} 秒无进展回应）`), // i18n-keep
        );
      }, stallMs);
    };

    writer.onack = (status) => {
      if (status.code !== 0) {
        settle(
          false,
          new Error(`${file.name} 上传失败（协议错误码 0x${status.code.toString(16)}）`), // i18n-keep
        );
        return;
      }
      arm();
    };
    writer.onprogress = (_blob: Blob, offset: number) => {
      arm();
      opts.onProgress?.(offset, file.size);
    };
    writer.oncomplete = () => {
      stream.sendEnd();
      settle(true);
    };
    writer.onerror = () => settle(false, new Error(`${file.name} 上传失败（本地读取失败）`)); // i18n-keep
    arm();
    writer.sendBlob(file);
  });
}

/**
 * Bounded retry: attempts = total tries (default 2 = 1 retry after failure);
 * before the n-th retry, sleep baseDelayMs*n first (default base 300ms).
 * Returns the actual attempt count for audit reporting. sleep is injectable
 * (tests avoid real waiting).
 */
export async function withRetry<T>(
  op: () => Promise<T>,
  opts: { attempts?: number; baseDelayMs?: number; sleep?: (ms: number) => Promise<void> } = {},
): Promise<{ value: T; attempts: number }> {
  const attempts = Math.max(1, opts.attempts ?? 2);
  const sleep =
    opts.sleep ??
    ((ms: number) =>
      new Promise<void>((r) => {
        setTimeout(r, ms);
      }));
  let lastErr: unknown;
  for (let attempt = 1; attempt <= attempts; attempt += 1) {
    try {
      return { value: await op(), attempts: attempt };
    } catch (err) {
      lastErr = err;
      if (attempt < attempts) {
        await sleep((opts.baseDelayMs ?? 300) * attempt);
      }
    }
  }
  throw lastErr;
}

/** Human-readable byte size (shown directly in the browser tree; directories show no size). */
export function formatRemoteSize(bytes: number): string {
  if (!Number.isFinite(bytes) || bytes <= 0) {
    return '-';
  }
  const units = ['B', 'KB', 'MB', 'GB', 'TB'];
  let value = bytes;
  let unit = 0;
  while (value >= 1024 && unit < units.length - 1) {
    value /= 1024;
    unit += 1;
  }
  return `${value >= 100 || unit === 0 ? Math.round(value) : value.toFixed(1)} ${units[unit]}`;
}
