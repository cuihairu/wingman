/**
 * Connection lifecycle hook (shared component, design §7 clause 3 item 1).
 *
 * Scope: connect/disconnect state machine + guacamole client lifecycle +
 * clipboard and file stream send/receive orchestration. **No UI at all** —
 * display mounting, toolbar, and error presentation live in upper-layer
 * components, so cockpit can reuse the same connection semantics in any
 * container (drawer, full-screen page, sidebar).
 *
 * State machine (tickets are single-use; reconnecting requires a new ticket,
 * hence no automatic reconnect):
 *
 *   idle ──activate()──> connecting ──client.connect()──> connected
 *                            │                                │
 *                            └──── ticket/handshake failure ──> error <───┘
 *                                                    (onerror → error)
 *
 * Key invariants:
 *  - on effect dependency change/unmount always disconnect and clear the stage
 *    (no ghost tunnels left behind);
 *  - if the component unmounts mid-connect (cancelled), no setState and no
 *    client creation;
 *  - view-only mode (readOnly) attaches no Keyboard/Mouse input surface.
 */
import { useCallback, useEffect, useRef, useState } from 'react';
import Guacamole from 'guacamole-common-js';
import type { Client, Keyboard } from 'guacamole-common-js';
import { guacDecodeBase64, guacDecodeBase64ToBytes, guacEncodeBase64 } from './base64';
import {
  type RemoteFileSystemObject,
  type RemotePhaseName,
  type RemoteSessionParams,
  type TicketClient,
} from './types';

export interface UseGuacamoleSessionOptions {
  /** true = connect; false = disconnect (controlled flag, maps to modal open) */
  active: boolean;
  /** Connection params (any change rebuilds the session — tickets are single-use) */
  params: RemoteSessionParams;
  /** Ticket client (injected so a second party can plug in its own API base) */
  ticketClient: TicketClient;
  /** Remote clipboard content update (text/* only, each chunk already acked) */
  onClipboard?: (text: string) => void;
  /** Remote file download complete (blob assembled; caller triggers browser download) */
  onFile?: (file: { filename: string; blob: Blob }) => void;
  /** Notification callback (upload success/failure, clipboard ack failure, etc.) */
  onNotify?: (kind: 'success' | 'error', text: string) => void;
  /** Canvas mount point ref (display element injected here; skip if empty) */
  stageRef: React.RefObject<HTMLDivElement>;
}

export interface GuacamoleSessionState {
  phase: RemotePhaseName;
  error: string;
  /** Most recent remote clipboard text received */
  clipboard: string;
  /**
   * Remote filesystem object (§15 SSH/SFTP tree): reported by guacd when the
   * SFTP subsystem comes up, cleared on session rebuild. RDP drive objects
   * arrive on this channel too (whether the UI uses them is up to the caller).
   */
  filesystem?: RemoteFileSystemObject;
  /**
   * Current session's one-time ticket (session lookup key for §15.1 file-op
   * audit reports; invalidated on session rebuild. Late reports after
   * disconnect are downgraded by the server to a no_session row).
   */
  ticket?: string;
  /** Current client (for sending; undefined when not connected) */
  client?: Client;
  /** Send text to the remote clipboard (single text/plain stream; no-op if disconnected or empty) */
  sendClipboard: (text: string) => void;
  /** Upload files (createFileStream + BlobWriter per file; no-op if disconnected) */
  uploadFiles: (files: FileList | null) => void;
}

/**
 * useGuacamoleSession returns the connection state machine and send channels.
 * The UI layer only reads phase/error/clipboard and calls
 * sendClipboard/uploadFiles.
 */
export function useGuacamoleSession(options: UseGuacamoleSessionOptions): GuacamoleSessionState {
  const { active, params, ticketClient, onClipboard, onFile, onNotify, stageRef } = options;
  const {
    agentId,
    protocol,
    port,
    username,
    password,
    domain,
    readOnly = false,
    record = false,
    width = 1280,
    height = 800,
  } = params;

  const clientRef = useRef<Client>();
  const [phase, setPhase] = useState<RemotePhaseName>('idle');
  const [error, setError] = useState('');
  const [clipboard, setClipboard] = useState('');
  const [filesystem, setFilesystem] = useState<RemoteFileSystemObject>();
  const [ticket, setTicket] = useState<string>();

  // Callbacks go into refs: callers usually pass inline arrows; adding them to
  // the effect dependencies would rebuild the session on every render (tickets
  // are single-use, so each rebuild wastes an issue + interrupts the pixel feed).
  const notifyRef = useRef(onNotify);
  notifyRef.current = onNotify;
  const clipboardRef = useRef(onClipboard);
  clipboardRef.current = onClipboard;
  const fileRef = useRef(onFile);
  fileRef.current = onFile;

  useEffect(() => {
    if (!active) {
      return undefined;
    }
    let cancelled = false;
    let client: Client | undefined;
    let keyboard: Keyboard | undefined;
    const cleanups: Array<() => void> = [];

    setPhase('connecting');
    setError('');
    setClipboard('');
    setFilesystem(undefined);
    setTicket(undefined);

    (async () => {
      try {
        const { ticket } = await ticketClient.issueTicket({
          agentId,
          protocol,
          port,
          username,
          password,
          domain,
          readOnly,
          record,
          width,
          height,
        });
        if (cancelled) {
          return;
        }
        // The ticket is only usable for audit lookup after being consumed (connect);
        // leave file-op reporting to the upper layer.
        setTicket(ticket);

        const tunnel = new Guacamole.WebSocketTunnel(ticketClient.tunnelURL(ticket));
        client = new Guacamole.Client(tunnel);
        clientRef.current = client;
        client.onerror = () => {
          if (!cancelled) {
            setPhase('error');
            setError('桌面会话异常断开，请重新打开'); // i18n-keep
          }
        };

        // Clipboard receive (design §14): accept text/* only; ack every blob or
        // the remote side stops sending.
        client.onclipboard = (stream, mimetype) => {
          if (!mimetype.startsWith('text/')) {
            stream.sendAck('unsupported', Guacamole.Status.Code.UNSUPPORTED);
            return;
          }
          let text = '';
          stream.onblob = (data) => {
            text += guacDecodeBase64(data);
            stream.sendAck('ok', Guacamole.Status.Code.SUCCESS);
          };
          stream.onend = () => {
            if (!cancelled && text) {
              setClipboard(text);
              clipboardRef.current?.(text);
            }
          };
        };

        // File download (design §15): onfile assembles blobs into a Blob and hands
        // it to the upper layer to trigger the browser download.
        client.onfile = (stream, filename, mimetype) => {
          const chunks: BlobPart[] = [];
          stream.onblob = (data) => {
            chunks.push(guacDecodeBase64ToBytes(data));
            stream.sendAck('ok', Guacamole.Status.Code.SUCCESS);
          };
          stream.onend = () => {
            if (cancelled) {
              return;
            }
            fileRef.current?.({
              filename: filename || 'remote-file',
              blob: new Blob(chunks, { type: mimetype || 'application/octet-stream' }),
            });
          };
        };

        // Filesystem object online (§15 SSH/SFTP tree): the object arrives when
        // the SFTP subsystem is ready after handshake; cleared by effect cleanup
        // on session rebuild/disconnect (already reset above).
        client.onfilesystem = (object) => {
          if (!cancelled) {
            setFilesystem(object);
          }
        };

        const stage = stageRef.current;
        if (!stage) {
          return;
        }
        const display = client.getDisplay();
        display.getElement().style.width = '100%';
        display.getElement().style.height = '100%';
        stage.appendChild(display.getElement());

        // Display scaling: scale the remote desktop proportionally to the stage
        // (scale is a method; 1.5.0 dist/esm confirmed — assigning only replaces
        // the method and breaks scaling)
        const fitScale = () => {
          if (display.getWidth() > 0 && stage.clientWidth > 0) {
            display.scale(
              Math.min(
                stage.clientWidth / display.getWidth(),
                stage.clientHeight / display.getHeight(),
              ),
            );
          }
        };
        display.onresize = () => fitScale();
        const onWindowResize = () => fitScale();
        window.addEventListener('resize', onWindowResize);

        // Keyboard/mouse injection: view-only mode attaches no input surface
        // (the UI has no send entry point either — defense in depth).
        if (!readOnly) {
          const mouse = new Guacamole.Mouse(display.getElement());
          mouse.onmousedown =
            mouse.onmouseup =
            mouse.onmousemove =
              (state) => {
                client?.sendMouseState(state);
              };
          keyboard = new Guacamole.Keyboard(document);
          keyboard.onkeydown = (keysym) => client?.sendKeyEvent(1, keysym);
          keyboard.onkeyup = (keysym) => client?.sendKeyEvent(0, keysym);
        }

        cleanups.push(() => window.removeEventListener('resize', onWindowResize));

        // Ticket goes in the connect data: WebSocketTunnel.connect builds
        // `base + '?' + data`; passing no data would produce a `?undefined`
        // polluting the query string (the server parses the ticket param).
        client.connect(`ticket=${encodeURIComponent(ticket)}`);
        if (!cancelled) {
          setPhase('connected');
        }
      } catch (e) {
        if (!cancelled) {
          setPhase('error');
          setError(e instanceof Error ? e.message : '桌面连接失败'); // i18n-keep
        }
      }
    })();

    return () => {
      cancelled = true;
      cleanups.forEach((fn) => fn());
      try {
        clientRef.current?.disconnect();
      } catch {
        // Disconnect failure needs no handling (the 5-minute server-side ticket
        // timeout is the backstop)
      }
      clientRef.current = undefined;
      if (stageRef.current) {
        stageRef.current.innerHTML = '';
      }
    };
  }, [
    active,
    agentId,
    protocol,
    port,
    username,
    password,
    domain,
    readOnly,
    record,
    width,
    height,
    ticketClient,
  ]);

  /** Send text to the remote clipboard (single text/plain stream; a non-success ack is reported) */
  const sendClipboard = useCallback((text: string) => {
    const client = clientRef.current;
    const trimmed = text.trim();
    if (!client || !trimmed) {
      return;
    }
    const stream = client.createClipboardStream('text/plain');
    stream.onack = (status) => {
      if (status.code !== Guacamole.Status.Code.SUCCESS) {
        notifyRef.current?.('error', `剪贴板发送失败（0x${status.code.toString(16)}）`); // i18n-keep
      }
    };
    stream.sendBlob(guacEncodeBase64(trimmed));
    stream.sendEnd();
  }, []);

  /** Upload files: createFileStream + BlobWriter chunks; manually sendEnd when done */
  const uploadFiles = useCallback((files: FileList | null) => {
    const client = clientRef.current;
    if (!client || !files || files.length === 0) {
      return;
    }
    Array.from(files).forEach((file) => {
      const stream = client.createFileStream(file.type || 'application/octet-stream', file.name);
      const writer = new Guacamole.BlobWriter(stream);
      writer.oncomplete = () => {
        stream.sendEnd();
        notifyRef.current?.('success', `${file.name} 上传完成`); // i18n-keep
      };
      writer.onerror = () => notifyRef.current?.('error', `${file.name} 上传失败`); // i18n-keep
      writer.sendBlob(file);
    });
  }, []);

  return {
    phase,
    error,
    clipboard,
    filesystem,
    ticket,
    client: clientRef.current,
    sendClipboard,
    uploadFiles,
  };
}
