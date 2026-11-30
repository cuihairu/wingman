/**
 * Remote file browser (shared component, design §15 SSH/SFTP tree).
 *
 * Purely controlled: the filesystem object is reported by useGuacamoleSession
 * and injected via props; no connection logic lives here. Capability limits are
 * protocol limits (the 1.5.x wire protocol only has get/put): list directory /
 * download / upload; no delete/rename — not a UI choice, the protocol lacks them.
 *
 * Second version (§15.1): browser-side pagination for large directories (one
 * protocol get returns the whole directory body; no server-side pagination),
 * transfer progress with bounded retries, and download/upload results reported
 * through the audit callback (listing is too frequent to audit). Permissions
 * follow the §14/§15 precedent (send/receive asymmetry): view-only mode may
 * browse and download (read-only actions); upload is rendered only in takeover mode.
 */
import { useCallback, useEffect, useRef, useState } from 'react';
import { Button, Progress, Space, Table, Tooltip, Typography } from 'antd';
import {
  ArrowUpOutlined,
  DownloadOutlined,
  FileOutlined,
  FolderFilled,
  ReloadOutlined,
  UploadOutlined,
} from '@ant-design/icons';
import type { ColumnsType } from 'antd/es/table';
import {
  downloadRemoteFile,
  formatRemoteSize,
  joinRemotePath,
  listRemoteDirectory,
  uploadRemoteFile,
  withRetry,
} from './filesystem';
import type { RemoteFileEntry, RemoteFileOpAudit, RemoteFileSystemObject } from './types';

const { Text } = Typography;

/** In-flight transfer (progress bar render; key = kind:name) */
interface ActiveTransfer {
  kind: 'download' | 'upload';
  current: number;
  total?: number;
}

export interface RemoteFileBrowserProps {
  /** Filesystem object reported by the session (SSH=SFTP; RDP drive, same protocol) */
  fs: RemoteFileSystemObject;
  /** true view-only: hide the upload entry (download/browse still work) */
  readOnly: boolean;
  /** Ephemeral feedback (upload success/failure, directory listing failure, etc.) */
  notify: (kind: 'success' | 'error', text: string) => void;
  /**
   * File-op audit callback (final download/upload results; listing not reported).
   * Optional: when no consumer (cockpit second-party has no audit endpoint), skip
   * reporting. The ticket is injected by the container layer.
   */
  audit?: (op: RemoteFileOpAudit) => void;
  /** Rows per page (browser-side pagination; no server-side pagination), default 50 */
  pageSize?: number;
  /** List scroll area height (px), default 240 */
  height?: number;
}

/** Trigger a browser download (same implementation as the panel's onfile). */
function saveBlobDownload(filename: string, blob: Blob) {
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = filename;
  a.click();
  URL.revokeObjectURL(url);
}

/** RemoteFileBrowser remote file tree browser (list/download/upload). */
export default function RemoteFileBrowser({
  fs,
  readOnly,
  notify,
  audit,
  pageSize = 50,
  height = 240,
}: RemoteFileBrowserProps) {
  // Paths are represented as segments (root = []), shared by breadcrumb and navigation
  const [segments, setSegments] = useState<string[]>([]);
  const [entries, setEntries] = useState<RemoteFileEntry[]>([]);
  const [loading, setLoading] = useState(false);
  const [transfers, setTransfers] = useState<Record<string, ActiveTransfer>>({});
  const fileInputRef = useRef<HTMLInputElement>(null);

  const path = segments.length === 0 ? '/' : `/${segments.join('/')}`;

  const setTransfer = (key: string, t: ActiveTransfer | null) => {
    setTransfers((prev) => {
      const next = { ...prev };
      if (t === null) {
        delete next[key];
      } else {
        next[key] = t;
      }
      return next;
    });
  };

  const load = useCallback(
    async (dir: string) => {
      setLoading(true);
      try {
        const list = await listRemoteDirectory(fs, dir);
        // Directories first, names ascending (guacd listing order is not guaranteed)
        list.sort(
          (a, b) => Number(b.directory) - Number(a.directory) || a.name.localeCompare(b.name),
        );
        setEntries(list);
      } catch (e) {
        notify('error', e instanceof Error ? e.message : '目录读取失败'); // i18n-keep
      } finally {
        setLoading(false);
      }
    },
    [fs, notify],
  );

  useEffect(() => {
    load(path);
  }, [load, path]);

  const enter = (name: string) => setSegments((prev) => [...prev, name]);
  const jump = (depth: number) => setSegments((prev) => prev.slice(0, depth));

  const handleDownload = async (entry: RemoteFileEntry) => {
    const key = `download:${entry.name}`;
    const fullPath = joinRemotePath(path, entry.name);
    setTransfer(key, { kind: 'download', current: 0, total: entry.size });
    try {
      const { value, attempts } = await withRetry(
        () =>
          downloadRemoteFile(fs, fullPath, {
            onProgress: (current) =>
              setTransfer(key, { kind: 'download', current, total: entry.size }),
          }),
        { attempts: 2 },
      );
      saveBlobDownload(value.filename, value.blob);
      notify('success', `已下载 ${value.filename}`); // i18n-keep
      audit?.({
        action: 'download',
        path: fullPath,
        result: 'ok',
        sizeBytes: value.blob.size,
        attempts,
      });
    } catch (e) {
      const message = e instanceof Error ? e.message : `${entry.name} 下载失败`; // i18n-keep
      notify('error', message);
      audit?.({
        action: 'download',
        path: fullPath,
        result: 'fail',
        sizeBytes: entry.size,
        error: message,
      });
    } finally {
      setTransfer(key, null);
    }
  };

  const onFileChange = async (e: React.ChangeEvent<HTMLInputElement>) => {
    const files = e.target.files;
    e.target.value = ''; // reset so picking the same file again fires change (matches toolbar upload)
    if (!files || files.length === 0) {
      return;
    }
    for (const file of Array.from(files)) {
      const key = `upload:${file.name}`;
      const fullPath = joinRemotePath(path, file.name);
      setTransfer(key, { kind: 'upload', current: 0, total: file.size });
      try {
        const { attempts } = await withRetry(
          () =>
            uploadRemoteFile(fs, file, path, {
              onProgress: (current, total) =>
                setTransfer(key, { kind: 'upload', current, total: total ?? file.size }),
            }),
          { attempts: 2 },
        );
        notify('success', `${file.name} 上传完成`); // i18n-keep
        audit?.({
          action: 'upload',
          path: fullPath,
          result: 'ok',
          sizeBytes: file.size,
          attempts,
        });
      } catch (err) {
        const message = err instanceof Error ? err.message : `${file.name} 上传失败`; // i18n-keep
        notify('error', message);
        audit?.({
          action: 'upload',
          path: fullPath,
          result: 'fail',
          sizeBytes: file.size,
          error: message,
        });
      } finally {
        setTransfer(key, null);
      }
    }
    load(path);
  };

  const columns: ColumnsType<RemoteFileEntry> = [
    {
      title: '名称', // i18n-keep
      dataIndex: 'name',
      render: (name: string, entry) =>
        entry.directory ? (
          <Button
            type="link"
            size="small"
            icon={<FolderFilled />}
            onClick={() => enter(name)}
            style={{ padding: 0 }}
          >
            {name}
          </Button>
        ) : (
          <Space size="small">
            <FileOutlined />
            <Text style={{ fontSize: 13 }}>{name}</Text>
          </Space>
        ),
    },
    {
      title: '大小', // i18n-keep
      dataIndex: 'size',
      width: 90,
      render: (size: number, entry) => (
        <Text type="secondary" style={{ fontSize: 12 }}>
          {entry.directory ? '' : formatRemoteSize(size)}
        </Text>
      ),
    },
    {
      title: '操作', // i18n-keep
      key: 'actions',
      width: 90,
      render: (_, entry) =>
        entry.directory ? null : (
          <Tooltip title="下载到本机" /* i18n-keep: user-visible tooltip */>
            {/* i18n-keep */}
            <Button
              type="text"
              size="small"
              icon={<DownloadOutlined />}
              data-testid={`remote-fs-download-${entry.name}`}
              onClick={() => handleDownload(entry)}
            />
          </Tooltip>
        ),
    },
  ];

  return (
    <div data-testid="remote-file-browser">
      {/* Path navigation + refresh + upload */}
      <Space
        style={{ width: '100%', justifyContent: 'space-between', marginBottom: 8 }}
        align="center"
      >
        <Space size="small" wrap>
          {segments.length > 0 && (
            <Button
              size="small"
              icon={<ArrowUpOutlined />}
              onClick={() => jump(segments.length - 1)}
              title="上一级" // i18n-keep
            />
          )}
          <BreadcrumbNav segments={segments} onJump={jump} />
        </Space>
        <Space size="small">
          <Button size="small" icon={<ReloadOutlined />} onClick={() => load(path)}>
            刷新{/* i18n-keep */}
          </Button>
          {!readOnly && (
            <>
              <Button
                size="small"
                icon={<UploadOutlined />}
                onClick={() => fileInputRef.current?.click()}
              >
                上传到当前目录{/* i18n-keep */}
              </Button>
              <input
                ref={fileInputRef}
                type="file"
                multiple
                hidden
                onChange={onFileChange}
                data-testid="remote-fs-upload-input"
              />
            </>
          )}
        </Space>
      </Space>
      {Object.entries(transfers).length > 0 && (
        <div data-testid="remote-fs-transfers" style={{ marginBottom: 8 }}>
          {Object.entries(transfers).map(([key, t]) => {
            const label = `${t.kind === 'download' ? '下载' : '上传'} ${key.slice(key.indexOf(':') + 1)}`; // i18n-keep
            const pct = t.total
              ? Math.min(100, Math.floor((t.current / t.total) * 100))
              : undefined;
            return (
              <div key={key} style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
                <Text style={{ fontSize: 12, flexShrink: 0 }} type="secondary">
                  {label}
                </Text>
                <div style={{ flex: 1 }}>
                  <Progress
                    percent={pct ?? 100}
                    showInfo={pct !== undefined}
                    status={pct === undefined ? 'active' : 'normal'}
                    size="small"
                    data-testid={`remote-fs-progress-${key}`}
                  />
                </div>
                {pct === undefined && (
                  <Text style={{ fontSize: 12 }} type="secondary">
                    {formatRemoteSize(t.current)}
                  </Text>
                )}
              </div>
            );
          })}
        </div>
      )}
      <Table<RemoteFileEntry>
        size="small"
        rowKey={(r) => r.name}
        columns={columns}
        dataSource={entries}
        loading={loading}
        pagination={{
          pageSize,
          hideOnSinglePage: true,
          showSizeChanger: false,
          showTotal: (total) => `共 ${total} 项`, // i18n-keep
        }}
        scroll={{ y: height }}
        locale={{ emptyText: '（空目录）' }} // i18n-keep
      />
    </div>
  );
}

/** Breadcrumb: root + each directory level, click any level to jump. */
function BreadcrumbNav({
  segments,
  onJump,
}: {
  segments: string[];
  onJump: (depth: number) => void;
}) {
  return (
    <Text style={{ fontSize: 13 }}>
      <Button type="link" size="small" style={{ padding: 0 }} onClick={() => onJump(0)}>
        根目录{/* i18n-keep */}
      </Button>
      {segments.map((seg, i) => (
        <span key={`${i}-${seg}`}>
          {' / '}
          {i < segments.length - 1 ? (
            <Button type="link" size="small" style={{ padding: 0 }} onClick={() => onJump(i + 1)}>
              {seg}
            </Button>
          ) : (
            seg
          )}
        </span>
      ))}
    </Text>
  );
}
