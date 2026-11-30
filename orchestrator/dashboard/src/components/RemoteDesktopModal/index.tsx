/**
 * Remote desktop modal (Guacamole pixel surface, P0 + phase two) — a **thin shell**.
 *
 * All real capability lives in the shared `@/components/RemoteDesktop` module
 * (the four pieces extracted per design §7 item 3: connection lifecycle hook /
 * ticket-fetching client / error-and-fallback display / view-and-control and
 * toolbar). This file only handles wingman-side container decisions: the Modal
 * wrapper + default ticket client + title assembly.
 *
 * Why keep this layer: the cockpit side wants a "panel in any container"
 * (drawer / fullscreen page), while the wingman Agents page wants a "modal".
 * Both share the same connection semantics — that's exactly why the shared
 * module was extracted. This shell is a replaceable container adapter, not
 * where the logic lives.
 *
 * Historical exports are preserved: `guacEncodeBase64` / `guacDecodeBase64`
 * are re-exported here so existing callers and tests need no path changes
 * (ownership of the utility functions has moved to the shared module).
 */
import { useMemo } from 'react';
import { Modal } from 'antd';
import RemoteDesktopPanel from '@/components/RemoteDesktop/RemoteDesktopPanel';
import { createWingmanTicketClient } from '@/components/RemoteDesktop';
import {
  guacDecodeBase64,
  guacEncodeBase64,
  REMOTE_PROTOCOL_LABEL,
  type RemoteFileOpAudit,
  type RemoteProtocol,
  type TicketClient,
} from '@/components/RemoteDesktop';
import { reportRemoteFileOp } from '@/services/remote';

export { guacDecodeBase64, guacEncodeBase64 };

export interface RemoteDesktopModalProps {
  open: boolean;
  onCancel: () => void;
  agentId: string;
  protocol: RemoteProtocol;
  port?: number;
  username?: string;
  password?: string;
  domain?: string;
  /** true = view-only, false = control (backend enforces via desktop:control) */
  readOnly?: boolean;
  /** Session recording (requires server-side dual recording paths configured, otherwise ticket requests return 400) */
  record?: boolean;
  /** Fill missing fields with stored credentials from the vault (vault.go): explicit values take precedence */
  useSaved?: boolean;
  width?: number;
  height?: number;
  /** Canvas height (px), defaults to 480 */
  stageHeight?: number;
  /**
   * Ticket client override (defaults to this repo's Go server). Second parties
   * such as cockpit can inject their own API base without forking the component.
   */
  ticketClient?: TicketClient;
}

/** RemoteDesktopModal — remote desktop modal (container adapter). */
export default function RemoteDesktopModal({
  open,
  onCancel,
  agentId,
  protocol,
  port,
  username,
  password,
  domain,
  readOnly = false,
  record = false,
  useSaved,
  width = 1280,
  height = 800,
  stageHeight = 480,
  ticketClient,
}: RemoteDesktopModalProps) {
  // Module-level singleton for the default client: creating a new object on each
  // render changes the hook's ticketClient dependency → rebuilds the session →
  // wastes one-time tickets.
  const defaultClient = useMemo(() => createWingmanTicketClient(), []);
  const client = ticketClient ?? defaultClient;

  // File operation audit reporting (§15.1): best-effort, fails silently
  // (auditing must not interrupt the main operation flow)
  const handleAudit = (op: RemoteFileOpAudit) => {
    reportRemoteFileOp(op).catch(() => undefined);
  };

  const params = useMemo(
    () => ({
      agentId,
      protocol,
      port,
      username,
      password,
      domain,
      readOnly,
      record,
      useSaved,
      width,
      height,
    }),
    [
      agentId,
      protocol,
      port,
      username,
      password,
      domain,
      readOnly,
      record,
      useSaved,
      width,
      height,
    ],
  );

  return (
    <Modal
      title={`远程桌面 - ${agentId} (${REMOTE_PROTOCOL_LABEL[protocol]}${readOnly ? ' · 监看' : ' · 接管'}${record ? ' · 录制中' : ''})`} // i18n-keep
      open={open}
      onCancel={onCancel}
      footer={null}
      width={1024}
      destroyOnClose
      forceRender
    >
      <RemoteDesktopPanel
        active={open}
        params={params}
        ticketClient={client}
        height={stageHeight}
        onRetry={onCancel}
        audit={handleAudit}
      />
    </Modal>
  );
}
