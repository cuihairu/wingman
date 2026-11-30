/**
 * Remote desktop shared-module entry point (Guacamole pixel surface, design §7 item 3).
 *
 * Consumers import only from here; the second dashboard (cockpit) plugs in
 * through the same entry, avoiding each copying connection-management logic
 * and forking the protocol details (design §7 item 3 explicitly forbids the
 * copy-paste). The four pieces map to:
 *
 *  - connection lifecycle hook → useGuacamoleSession
 *  - ticket client             → TicketClient (interface) + createWingmanTicketClient
 *  - error & degradation UI    → RemoteErrorNotice / classifyRemoteError
 *  - view/takeover + toolbar   → RemoteDesktopToolbar
 */
import { createRemoteTicket, guacamoleWSPath } from '@/services/remote';
import type { RemoteSessionParams, TicketClient } from './types';

/** wingman default ticket client (talks to this repo's Go server /api/remote/*) */
export const createWingmanTicketClient = (): TicketClient => ({
  issueTicket: (params: RemoteSessionParams) => createRemoteTicket(params),
  // Returns a clean base URL only: the ticket is passed by
  // useGuacamoleSession as the connect data (WebSocketTunnel.connect
  // concatenates `base + '?' + data`; see the guacamoleWSPath comment)
  tunnelURL: () => guacamoleWSPath(),
});

export { default as RemoteDesktopPanel } from './RemoteDesktopPanel';
export { default as RemoteDesktopToolbar } from './RemoteDesktopToolbar';
export { default as RemoteSessionReportModal } from './RemoteSessionReportModal';
export type { RemoteSessionReportModalProps } from './RemoteSessionReportModal';
export { default as RemoteErrorNotice, classifyRemoteError } from './RemoteErrorNotice';
export type {
  ClassifiedRemoteError,
  RemoteErrorKind,
  RemoteErrorNoticeProps,
} from './RemoteErrorNotice';
export { default as RemoteFileBrowser } from './RemoteFileBrowser';
export type { RemoteFileBrowserProps } from './RemoteFileBrowser';
export { default as RemoteRecordingPlayer } from './RemoteRecordingPlayer';
export type { RemoteRecordingPlayerProps } from './RemoteRecordingPlayer';
export { createRecordingPlayer, formatRecordingTime } from './recordingPlayer';
export type { RecordingPlayer, RecordingPlayerEvents } from './recordingPlayer';
export type { RemoteFileOpAudit } from './types';
export { useGuacamoleSession } from './useGuacamoleSession';
export type { GuacamoleSessionState, UseGuacamoleSessionOptions } from './useGuacamoleSession';
export {
  downloadRemoteFile,
  formatRemoteSize,
  joinRemotePath,
  listRemoteDirectory,
  remoteBaseName,
  uploadRemoteFile,
} from './filesystem';
export { guacDecodeBase64, guacDecodeBase64ToBytes, guacEncodeBase64 } from './base64';
export { protocolCapabilities, REMOTE_PROTOCOL_LABEL } from './types';
export type {
  ProtocolCapabilities,
  RemoteFileEntry,
  RemoteFileSystemObject,
  RemotePhaseName,
  RemoteProtocol,
  RemoteSessionParams,
  RemoteStreamIn,
  RemoteStreamOut,
  RemoteTicket,
  TicketClient,
} from './types';
