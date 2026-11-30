/**
 * Remote desktop (Guacamole pixel surface) service.
 * @description Ticket request + WS tunnel parameters + session recording
 *              retrieval. Backend: orchestrator/server internal/handlers/
 *              guacamole.go and recordings.go; design doc:
 *              docs/remote-gateway-guacamole-design.md.
 *
 * Connection protocol/parameter types are defined solely by the shared
 * module `@/components/RemoteDesktop/types` (design §7 rule 3 forbids a
 * second copy forked elsewhere); this module only binds the concrete
 * endpoints for talking to this repo's Go server.
 */

import { request } from '@umijs/max';
import type {
  RemoteFileOpAudit,
  RemoteProtocol,
  RemoteSessionParams,
  RemoteTicket,
} from '@/components/RemoteDesktop/types';
import type { ApiResponse } from './wingman';

/** @deprecated Use the shared module's RemoteSessionParams for ticket request params */
export type RemoteTicketParams = RemoteSessionParams;

/** @deprecated Use the shared module's RemoteProtocol for the protocol enum */
export type { RemoteProtocol };

/**
 * Request a one-time desktop connection ticket. Auth goes through the login
 * token (desktop:view / desktop:control permissions); the ticket itself is
 * the WS credential.
 */
export async function createRemoteTicket(params: RemoteTicketParams): Promise<RemoteTicket> {
  const res = await request<ApiResponse<RemoteTicket>>('/api/remote/tickets', {
    method: 'POST',
    data: params,
  });
  if (!res?.success || !res.data?.ticket) {
    throw new Error(res?.error || '申请桌面连接票据失败'); // i18n-keep: asserted in remote.test.ts
  }
  return res.data;
}

/**
 * Base URL of the Guacamole WS tunnel (no query string; the ticket travels
 * in the connect data).
 *
 * guacamole-common-js's WebSocketTunnel.connect(data) concatenates
 * `tunnelURL + '?' + data` verbatim — if the base URL already carried
 * `?ticket=...`, appending once more produces `?ticket=xxx?undefined`,
 * polluting the ticket into `xxx?undefined` (server-side 401). So this only
 * returns a clean base URL; the caller passes `ticket=<enc>` as the connect
 * data (the server's HandleWS likewise parses ticket as a query parameter).
 *
 * loc is injectable: an https page must upgrade to wss (otherwise a TLS
 * page would downgrade the pixel tunnel to plaintext). jsdom cannot rewrite
 * location.protocol, so the parameter stays for unit-test coverage of that
 * branch, and SSR/test environments can specify the origin explicitly.
 */
export function guacamoleWSPath(loc: Pick<Location, 'protocol' | 'host'> = location): string {
  const proto = loc.protocol === 'https:' ? 'wss' : 'ws';
  return `${proto}://${loc.host}/api/remote/guacamole`;
}

// ---------- Session recording retrieval (design §16: desktop:view lists/downloads, desktop:control deletes) ----------

export interface RecordingEntry {
  /** Recording file name ({agentID}-{sessionID}.mjs, generated gateway-side) */
  name: string;
  sizeBytes: number;
  /** Modification time, RFC3339 (UTC) */
  modifiedAt: string;
}

/** List session recordings (newest modification first); the backend returns 501 + guidance when recording is not configured */
export async function listRecordings(): Promise<RecordingEntry[]> {
  const res = await request<ApiResponse<RecordingEntry[]>>('/api/remote/recordings');
  if (!res?.success) {
    // The 501 error/hint is thrown as-is so the caller can show setup guidance
    throw new Error(res?.error || '获取会话录像列表失败'); // i18n-keep: asserted in remote.test.ts
  }
  return res.data || [];
}

/**
 * Fetch a session recording as a Blob (used by the §16 replay panel; auth
 * goes through the request interceptor's Bearer header — a bare <a href>
 * cannot be used since it carries no token).
 */
export async function fetchRecordingBlob(name: string): Promise<Blob> {
  const res = await request<Blob>(`/api/remote/recordings/${encodeURIComponent(name)}/download`, {
    responseType: 'blob',
  });
  return res instanceof Blob ? res : new Blob([res as unknown as BlobPart]);
}

/**
 * Download a session recording to the browser (.mjs is the Guacamole
 * session format and can be converted offline to mp4 with the official
 * guacenc; it can also be replayed directly in the browser —
 * RemoteRecordingPlayer goes through fetchRecordingBlob).
 */
export async function downloadRecording(name: string): Promise<void> {
  const blob = await fetchRecordingBlob(name);
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = name;
  a.click();
  URL.revokeObjectURL(url);
}

/** Delete a session recording (desktop:control; the server records a desktop.recording_delete audit) */
export async function deleteRecording(name: string): Promise<void> {
  const res = await request<ApiResponse<null>>(
    `/api/remote/recordings/${encodeURIComponent(name)}`,
    { method: 'DELETE' },
  );
  if (!res?.success) {
    throw new Error(res?.error || '删除会话录像失败'); // i18n-keep: asserted in remote.test.ts
  }
}

// ---------- Session audit report (design §11 P1: an aggregable view of session terminal states) ----------

/** One finished remote desktop session (no credentials or screen content) */
export interface RemoteSessionEntry {
  id: number;
  /** Gateway session ID; shares its origin with the recording file name so they can be correlated */
  sessionId: string;
  agentId: string;
  operator: string;
  protocol: RemoteProtocol;
  host: string;
  port: number;
  /** true = view only / false = take over */
  readOnly: boolean;
  record: boolean;
  /** Recording file name (when recorded); links straight to the recording list */
  recordingName?: string;
  /** closed = normal disconnect / failed = connection failed */
  status: 'closed' | 'failed';
  failReason?: string;
  startedAt: string;
  endedAt?: string;
  durationMs: number;
}

/** Range summary (unaffected by pagination) */
export interface RemoteSessionSummary {
  total: number;
  closed: number;
  failed: number;
  recorded: number;
  control: number;
  viewOnly: number;
  totalMsSum: number;
}

/** Dimension aggregation row */
export interface RemoteSessionGroup {
  key: string;
  count: number;
  msSum: number;
  failed: number;
}

/** Time trend bucket */
export interface RemoteSessionBucket {
  bucket: string;
  count: number;
  failed: number;
  msSum: number;
}

/** Report query params (all optional; empty values mean no filtering) */
export interface RemoteSessionQuery {
  page?: number;
  size?: number;
  agentId?: string;
  protocol?: RemoteProtocol;
  operator?: string;
  status?: 'closed' | 'failed';
  /** view = view only / control = take over */
  mode?: 'view' | 'control';
  record?: boolean;
  /** RFC3339 */
  start?: string;
  end?: string;
  /** Grouping dimension, default protocol */
  groupBy?: 'protocol' | 'operator' | 'agentId';
  /** Time bucket granularity, default day */
  bucket?: 'hour' | 'day' | 'week' | 'month';
}

export interface RemoteSessionReport {
  data: RemoteSessionEntry[];
  total: number;
  page: number;
  size: number;
  summary: RemoteSessionSummary;
  groups: RemoteSessionGroup[];
  buckets: RemoteSessionBucket[];
}

/**
 * Query the remote desktop session audit report. Requires desktop:view (the
 * report is read-only and grants no takeover capability).
 *
 * One request returns the list + summary + dimension aggregation + time
 * trend together: the four report views must agree on their numbers, and
 * splitting them across four endpoints would sooner or later produce
 * mismatches like "12 rows in the list, 13 in the summary".
 */
export async function listRemoteSessions(
  query: RemoteSessionQuery = {},
): Promise<RemoteSessionReport> {
  const params = new URLSearchParams();
  Object.entries(query).forEach(([key, value]) => {
    if (value !== undefined && value !== null && value !== '') {
      params.set(key, String(value));
    }
  });
  const qs = params.toString();
  const res = await request<ApiResponse<RemoteSessionReport>>(
    `/api/remote/sessions${qs ? `?${qs}` : ''}`,
  );
  if (!res?.success) {
    throw new Error(res?.error || '获取会话审计报表失败'); // i18n-keep: asserted in remote.test.ts
  }
  const payload = res.data;
  return {
    data: payload?.data || [],
    total: payload?.total || 0,
    page: payload?.page || 1,
    size: payload?.size || 20,
    summary: payload?.summary || {
      total: 0,
      closed: 0,
      failed: 0,
      recorded: 0,
      control: 0,
      viewOnly: 0,
      totalMsSum: 0,
    },
    groups: payload?.groups || [],
    buckets: payload?.buckets || [],
  };
}

// ---------- File operation audit reporting (design §15.1, second revision) ----------

/**
 * Report the final result of SFTP browser file operations (download/upload)
 * so the server can persist an audit entry. Best-effort: network failures
 * do not interrupt the main operation flow (callers fire-and-forget and
 * swallow errors). The server derives session/agent/operator from the
 * ticket and distrusts same-named fields in the request body; list is
 * high-frequency and not audited (same policy as the agents list).
 */
export async function reportRemoteFileOp(op: RemoteFileOpAudit): Promise<void> {
  await request<ApiResponse<null>>('/api/remote/file-ops', {
    method: 'POST',
    data: op,
  });
}
