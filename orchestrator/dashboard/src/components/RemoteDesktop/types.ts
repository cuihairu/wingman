/**
 * Type layer of the remote desktop shared module (Guacamole pixel surface).
 *
 * Design docs/remote-gateway-guacamole-design.md §7 item 3 fixes the
 * extraction boundary at four pieces: the connection lifecycle hook, the
 * ticket client, error & degradation UI, and view/takeover switching with
 * toolbar. This file is the type contract all four depend on — **it imports
 * no React or wingman-private modules**, so any consumer (cockpit dashboard
 * etc.) can reuse it directly.
 */

/** Desktop protocol (aligned with the backend guacSupportedProtocol: rdp/vnc/ssh) */
export type RemoteProtocol = 'rdp' | 'vnc' | 'ssh';

/** Protocol display name (cockpit may use its own names; mapping lives with the consumer) */
export const REMOTE_PROTOCOL_LABEL: Record<RemoteProtocol, string> = {
  rdp: 'RDP',
  vnc: 'VNC',
  ssh: 'SSH',
};

/** Connection parameters for one remote session (input to the ticket request) */
export interface RemoteSessionParams {
  /** Target agent (host = IP from the server registry; frontend cannot pick an address) */
  agentId: string;
  protocol: RemoteProtocol;
  /** Protocol default port (rdp 3389 / vnc 5900 / ssh 22); 0 or omitted uses the default */
  port?: number;
  username?: string;
  password?: string;
  domain?: string;
  /** Read-only viewing (false means takeover, which requires desktop:control) */
  readOnly?: boolean;
  /** Session recording (§16): ticket gets 400 if the server lacks both recording paths */
  record?: boolean;
  /**
   * Fill missing fields from stored credentials (credential vault, vault.go):
   * explicitly provided values win; a locked vault returns 423 and a missing
   * entry returns 404
   */
  useSaved?: boolean;
  width?: number;
  height?: number;
}

/** Single-use connection ticket (valid for 5 minutes, consumed once) */
export interface RemoteTicket {
  ticket: string;
  /** RFC3339 */
  expiresAt: string;
}

/**
 * Ticket client (§7 item 3, the second piece).
 *
 * Abstracted into an interface instead of calling wingman's
 * `@/services/remote` directly: DG-6 requires one implementation of the
 * guacd gateway, ticketing and audit ("don't write the same thing twice"),
 * but the two sides may differ in deployment prefix/auth (cockpit may use
 * its own API base). Consumers only implement this interface; the shared
 * module needs no changes.
 */
export interface TicketClient {
  /** Issue a single-use ticket */
  issueTicket(params: RemoteSessionParams): Promise<RemoteTicket>;
  /** Ticket → WS tunnel URL (the ticket is the credential; query channel see design §13.1) */
  tunnelURL(ticket: string): string;
}

/** Connection state machine (public shape of §7 item 3's first piece) */
export type RemotePhaseName = 'idle' | 'connecting' | 'connected' | 'error';

/** Capability matrix: per-protocol differences at the Guacamole layer (design §15 file channel) */
export interface ProtocolCapabilities {
  /** File transfer channel (RFB has no file channel; always false for VNC) */
  fileTransfer: boolean;
  /** File channel hint (consumers may substitute their own wording) */
  fileTransferHint: string;
}

/**
 * Protocol capability derivation. Pure function — shared module and
 * consumers use the same decision, avoiding forks such as "VNC shows an
 * upload button but the backend has no channel".
 */
export function protocolCapabilities(protocol: RemoteProtocol): ProtocolCapabilities {
  if (protocol === 'ssh') {
    return { fileTransfer: true, fileTransferHint: '经 SFTP 传到远端家目录' }; // i18n-keep
  }
  if (protocol === 'rdp') {
    return {
      fileTransfer: true,
      fileTransferHint: '经 RDP 驱动器重定向（远端"计算机"里可见共享盘）', // i18n-keep
    };
  }
  return { fileTransfer: false, fileTransferHint: '' };
}

/** One file entry in a guacd directory listing (JSON contract, design §15) */
export interface RemoteFileEntry {
  name: string;
  directory: boolean;
  mimetype: string;
  /** Size in bytes; directories are always 0 */
  size: number;
}

/** Remote input stream (minimal structured surface of Guacamole.InputStream, easy to fake) */
export interface RemoteStreamIn {
  onblob?: (data: string) => void;
  onend?: () => void;
  sendAck(message: string, code: number): void;
}

/** Remote output stream (structured minimal surface of Guacamole.OutputStream) */
export interface RemoteStreamOut {
  onack?: (status: { code: number; message: string }) => void;
  sendBlob(data: string): void;
  sendEnd(): void;
}

/**
 * Remote filesystem object (structured minimal surface of the Guacamole.Object
 * served by guacd's `filesystem` instruction). SSH sessions report it via
 * guacd with the SFTP subsystem; RDP drives use the same object protocol.
 * Directory/file contents are delivered as streams keyed by "name = absolute
 * path inside the object".
 *
 * Protocol boundary (the 1.5.x wire protocol only has get/put): **there are
 * no delete/rename instructions** — the file browser only offers
 * list/download/upload; deletion is infeasible at the protocol level (not a
 * UI choice).
 */
export interface RemoteFileSystemObject {
  index: number;
  requestInputStream(
    name: string,
    bodyCallback?: (stream: RemoteStreamIn, mimetype: string) => void,
  ): void;
  createOutputStream(mimetype: string, name: string): RemoteStreamOut;
}

/**
 * File-operation audit reporting payload (§15.1 v2, design §15.1 "Audit"
 * section). The client best-effort reports the final download/upload result;
 * the server resolves the session/agent/operator from the ticket (same-kind
 * request-body fields are not trusted), and high-frequency list operations
 * are not audited.
 */
export interface RemoteFileOpAudit {
  /** Session ticket (server lookup key; reports after close land as a degraded no_session row) */
  ticket?: string;
  action: 'download' | 'upload';
  /** Remote absolute path (including the filename) */
  path: string;
  result: 'ok' | 'fail';
  /** File size in bytes (included when known by the client) */
  sizeBytes?: number;
  /** Actual attempt count (>1 when a retry succeeded; cap 5) */
  attempts?: number;
  /** Final failure reason (present when result=fail; the server truncates before storing) */
  error?: string;
}
