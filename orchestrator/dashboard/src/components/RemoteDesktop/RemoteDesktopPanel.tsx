/**
 * Remote desktop panel (main shared-component entry point).
 *
 * Component layering (the four pieces of design §7 clause 3 converge here into
 * a usable unit):
 *
 *   useGuacamoleSession   connection lifecycle (ticket → WS → guacd), zero UI
 *   RemoteDesktopToolbar  view-only/takeover + recording indicator + clipboard + files
 *   RemoteErrorNotice     error classification and fallback presentation
 *   base64                stream payload encode/decode
 *   types                 TicketClient / protocol capabilities
 *
 * Consumers (wingman Agents page RemoteDesktopModal, cockpit drawer, etc.) only need to:
 *   1) provide a TicketClient (ticket issue + WS URL);
 *   2) pass connection params;
 *   3) decide the container (Modal / Drawer / full-screen div) — the panel assumes none.
 */
import { useCallback, useRef, useState } from 'react';
import { Spin, message } from 'antd';
import RemoteDesktopToolbar from './RemoteDesktopToolbar';
import RemoteErrorNotice from './RemoteErrorNotice';
import RemoteFileBrowser from './RemoteFileBrowser';
import { useGuacamoleSession } from './useGuacamoleSession';
import type { RemoteFileOpAudit, RemoteSessionParams, TicketClient } from './types';

export interface RemoteDesktopPanelProps {
  /** true = connect / false = disconnect (controlled) */
  active: boolean;
  /** Connection params (any field change rebuilds the session — tickets are single-use) */
  params: RemoteSessionParams;
  /** Ticket client (injected so a second party can plug in its own API base, DG-6) */
  ticketClient: TicketClient;
  /** Canvas height (px), default 480 */
  height?: number;
  /** Retry callback: shown on the error bar only when the session is retryable (error and retryable) */
  onRetry?: () => void;
  /** Custom notifier (default antd message; a second party can swap in its own toast) */
  notify?: (kind: 'success' | 'error', text: string) => void;
  /**
   * File-op audit callback (§15.1 second version). The panel fills in the current
   * ticket automatically (the server resolves the session from the ticket); if
   * omitted the browser still works, it just doesn't report. Audit failures do
   * not affect operations.
   */
  audit?: (op: RemoteFileOpAudit) => void;
}

/**
 * RemoteDesktopPanel remote desktop panel (no container shell). It owns its
 * connection state machine internally and disconnects on unmount/param change.
 */
export default function RemoteDesktopPanel({
  active,
  params,
  ticketClient,
  height = 480,
  onRetry,
  notify,
  audit,
}: RemoteDesktopPanelProps) {
  const stageRef = useRef<HTMLDivElement>(null);

  const handleNotify = useCallback(
    (kind: 'success' | 'error', text: string) => {
      if (notify) {
        notify(kind, text);
        return;
      }
      if (kind === 'success') {
        message.success(text);
      } else {
        message.error(text);
      }
    },
    [notify],
  );

  // File download: assemble into a Blob and trigger a browser download (design §15)
  const handleFile = useCallback(
    ({ filename, blob }: { filename: string; blob: Blob }) => {
      const url = URL.createObjectURL(blob);
      const a = document.createElement('a');
      a.href = url;
      a.download = filename;
      a.click();
      URL.revokeObjectURL(url);
      handleNotify('success', `已下载 ${filename}`); // i18n-keep
    },
    [handleNotify],
  );

  const handleCopyToLocal = useCallback(
    async (text: string) => {
      try {
        await navigator.clipboard.writeText(text);
        handleNotify('success', '已复制到本地剪贴板'); // i18n-keep
      } catch {
        handleNotify('error', '复制失败（浏览器剪贴板权限）'); // i18n-keep
      }
    },
    [handleNotify],
  );

  const { phase, error, clipboard, filesystem, ticket, sendClipboard, uploadFiles } =
    useGuacamoleSession({
      active,
      params,
      ticketClient,
      stageRef,
      onNotify: handleNotify,
      onFile: handleFile,
    });

  // File-op audit (§15.1): the panel injects the ticket (server resolves the session
  // from it); the callback goes into a ref so inline arrows don't become a
  // render-time change source for the browser props
  const auditRef = useRef(audit);
  auditRef.current = audit;
  const handleAudit = useCallback(
    (op: Omit<RemoteFileOpAudit, 'ticket'>) => {
      auditRef.current?.({ ...op, ticket });
    },
    [ticket],
  );

  // File browser expanded state (§15 SSH/SFTP tree). Collapsing/expanding the
  // browser only changes layout; the stage stays mounted — unmounting would
  // destroy the display element and the pixel feed could not recover.
  const [browserOpen, setBrowserOpen] = useState(false);

  return (
    <div data-testid="remote-desktop-panel">
      {phase === 'connecting' && (
        // Only nested mode (children required) supports tip; otherwise antd 5 warns
        <Spin
          tip="正在建立桌面会话…" /* i18n-keep: user-visible spinner tip */
          /* i18n-keep */ style={{ display: 'block', margin: '48px auto' }}
        >
          <div style={{ height: 120 }} />
        </Spin>
      )}
      {phase === 'error' && <RemoteErrorNotice error={error} onRetry={onRetry} />}
      {browserOpen && filesystem && (
        <div style={{ marginBottom: 8, border: '1px solid #f0f0f0', borderRadius: 4, padding: 8 }}>
          <RemoteFileBrowser
            fs={filesystem}
            readOnly={params.readOnly ?? false}
            notify={handleNotify}
            audit={audit ? handleAudit : undefined}
          />
        </div>
      )}
      <div
        ref={stageRef}
        data-testid="remote-stage"
        style={{ height, background: '#000', overflow: 'hidden' }}
      />
      <RemoteDesktopToolbar
        protocol={params.protocol}
        readOnly={params.readOnly ?? false}
        record={params.record ?? false}
        clipboard={clipboard}
        onSendClipboard={sendClipboard}
        onCopyToLocal={handleCopyToLocal}
        onUploadFiles={uploadFiles}
        fileBrowserReady={Boolean(filesystem)}
        fileBrowserOpen={browserOpen}
        onToggleFileBrowser={() => setBrowserOpen((v) => !v)}
      />
    </div>
  );
}
