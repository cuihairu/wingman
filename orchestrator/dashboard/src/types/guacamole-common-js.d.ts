/**
 * Minimal type declarations for guacamole-common-js (the community package
 * ships no complete d.ts; only the tunnel/client/input/stream surface used
 * by this project is declared here).
 *
 * The package's real shape is UMD: all constructors live on the default
 * export object (the webpack production build reports "possible exports:
 * default" — named ESM imports fail at the transpile layer). Runtime code
 * must therefore use `import Guacamole from 'guacamole-common-js'`; named
 * exports are for `import type` references only (erased after transpilation,
 * never touching the runtime shape).
 *
 * The stream API (InputStream/OutputStream/BlobWriter/ack codes) is declared
 * to match the observed 1.5.0 dist/esm shape, covering the clipboard and
 * file-transfer services (design §§14/15).
 */
declare module 'guacamole-common-js' {
  export interface GuacamoleMouseState {
    x: number;
    y: number;
    left: boolean;
    middle: boolean;
    right: boolean;
    up: boolean;
    down: boolean;
  }

  export interface GuacamoleDisplay {
    getElement(): HTMLElement;
    getWidth(): number;
    getHeight(): number;
    /**
     * Scale the display proportionally (1 = native resolution). In 1.5.0
     * this is a method, not a writable property (dist/esm shows
     * `this.scale = function(scale)`); assigning to it only replaces the
     * method and never scales anything — it must be called.
     */
    scale(scale: number): void;
    getScale(): number;
    showCursor(show: boolean): void;
    onUpdate?: (dirty: boolean) => void;
    onresize?: (width: number, height: number) => void;
  }

  /**
   * Minimal surface of the tunnel source for SessionRecording (when the
   * recording is a Blob it is provided by the adapter in recordingPlayer.ts
   * — the direct Blob branch in 1.5.0 has an upstream bug; see the header
   * note in recordingPlayer.ts).
   */
  export interface RecordingTunnelSource {
    connect(data?: string): void;
    sendMessage(elements: string[]): void;
    disconnect(): void;
    /** Takes over once SessionRecording is constructed: loads instructions one by one */
    oninstruction?: (opcode: string, args: string[]) => void;
    onerror?: (status: { message: string }) => void;
    onstatechange?: (state: number) => void;
  }

  export const Tunnel: {
    State: { CONNECTING: 0; OPEN: 1; CLOSED: 2; UNSTABLE: 3 };
  };

  /**
   * Guacamole protocol instruction parser (pure string handling, no DOM
   * dependency): feed instruction-stream text through receive, which calls
   * back oninstruction for each instruction; invalid streams throw Error.
   */
  export class Parser {
    oninstruction?: (opcode: string, args: string[]) => void;
    receive(text: string): void;
  }

  /**
   * Session recording playback (design §16 "Playback"): parsing of the
   * recording source begins in the constructor, frames are delimited by the
   * sync instruction's millisecond timestamps, and the playback position is
   * relative to the first frame. Play/pause/seek all run locally in the
   * browser and never go through the gateway.
   */
  export class SessionRecording {
    /** Recording source: direct Blob (buggy in 1.5.0, do not use) or tunnel adapter */
    constructor(source: Blob | RecordingTunnelSource);
    /** Playback display (a div wrapping canvases), to be attached to the DOM by the caller */
    getDisplay(): GuacamoleDisplay;
    isPlaying(): boolean;
    /** Current playback position (milliseconds relative to the first frame) */
    getPosition(): number;
    /** Total recording duration (milliseconds; constant once parsing completes) */
    getDuration(): number;
    play(): void;
    pause(): void;
    /** Seek to a position; playback continues after a seek while playing, stays paused while paused */
    seek(positionMs: number, callback?: () => void): void;
    /** Abort an in-progress seek (position stops where it reached) */
    cancel(): void;
    /** Stop parsing the recording (while playing with a Blob source, stops loading further frames) */
    abort(): void;
    connect(data?: string): void;
    disconnect(): void;
    /** Parsing complete (duration/frames ready; play/seek available) */
    onload?: () => void;
    /** Parsing failed (invalid instruction stream); playback is unavailable */
    onerror?: (message: string) => void;
    /** Parsing progress (fires each time a frame is closed): duration is total time, parsedSize is bytes parsed */
    onprogress?: (durationMs: number, parsedSize: number) => void;
    onplay?: () => void;
    onpause?: () => void;
    /** Position changes (both frame-by-frame playback advance and seeks go through here) */
    onseek?: (positionMs: number, current: number, total: number) => void;
  }

  export class WebSocketTunnel {
    constructor(url: string);
    uuid: string;
    state: number;
    onopen?: () => void;
    onclose?: (status: GuacamoleStatus) => void;
    onerror?: (status: GuacamoleStatus) => void;
    connect(): void;
    disconnect(): void;
  }

  export class Mouse {
    constructor(element: HTMLElement);
    onmousedown?: (state: GuacamoleMouseState) => void;
    onmouseup?: (state: GuacamoleMouseState) => void;
    onmousemove?: (state: GuacamoleMouseState) => void;
  }

  export class Keyboard {
    constructor(element: HTMLElement | Document | Window);
    onkeydown?: (keysym: number) => void;
    onkeyup?: (keysym: number) => void;
  }

  export class Touchscreen {
    constructor(element: HTMLElement);
    onmousedown?: (state: { x: number; y: number }) => void;
    onmousemove?: (state: { x: number; y: number }) => void;
    onmouseup?: (state: { x: number; y: number }) => void;
  }

  /** Remote-to-browser stream (clipboard/file download): receives a blob, acks chunk by chunk */
  export class InputStream {
    index: number;
    onblob?: (data: string) => void;
    onend?: () => void;
    sendAck(message: string, code: number): void;
  }

  /** Browser-to-remote stream (clipboard send/file upload): sends a blob, receives acks */
  export class OutputStream {
    index: number;
    onack?: (status: GuacamoleStatus) => void;
    sendBlob(data: string): void;
    sendEnd(): void;
  }

  /** Blob-to-base64 chunked upload (1.5.0 only has sendBlob; call sendEnd manually in the completion callback) */
  export class BlobWriter {
    constructor(stream: OutputStream);
    sendBlob(blob: Blob): void;
    oncomplete?: () => void;
    /** Only fires on local file read failures; server error acks do not come here (see onack) */
    onerror?: (status: GuacamoleStatus) => void;
    /** Fires when each blob's ack arrives (blob = file being sent, offset = bytes sent) */
    onprogress?: (blob: Blob, offset: number) => void;
    /**
     * Every ack is forwarded here — including error acks (verified in 1.5.0
     * dist/esm: after forwarding an error ack it returns immediately, the
     * send loop stalls and onerror never fires). Upload failure detection
     * must use status.code !== 0, otherwise the Promise never settles on failure.
     */
    onack?: (status: GuacamoleStatus) => void;
  }

  export interface GuacamoleStatus {
    code: number;
    message: string;
  }

  /**
   * Remote filesystem object (guacd `filesystem` instruction, design §15
   * SSH/SFTP tree): both directory bodies and file contents arrive through
   * input streams named "name = absolute path" (directory bodies are JSON
   * listings); uploads use createOutputStream (`put` instruction).
   */
  export class GuacamoleObject {
    index: number;
    /** Request the input stream for name (path within the object); callback fires when the body arrives */
    requestInputStream(
      name: string,
      bodyCallback?: (stream: InputStream, mimetype: string) => void,
    ): void;
    /** Create an output stream on the object (`put`; name is the path within the object, written at that path) */
    createOutputStream(mimetype: string, name: string): OutputStream;
    onbody?: (stream: InputStream, mimetype: string, name: string) => void;
    onundefine?: () => void;
  }

  export class Client {
    constructor(tunnel: WebSocketTunnel);
    getDisplay(): GuacamoleDisplay;
    connect(param?: string): void;
    disconnect(): void;
    sendMouseState(state: GuacamoleMouseState): void;
    sendKeyEvent(pressed: number, keysym: number): void;
    sendSize(width: number, height: number): void;
    /** Clipboard write channel (text/plain; read-only sessions hide the send UI) */
    createClipboardStream(mimetype: string): OutputStream;
    /** File upload channel (SSH=SFTP / RDP=drive redirection; VNC has no file channel) */
    createFileStream(mimetype: string, filename: string): OutputStream;
    /** Ack each received stream chunk (progress-driven: no ack, no more data from the remote side) */
    sendAck(index: number, message: string, code: number): void;
    /** Remote clipboard update (triggered per protocol capability on SSH/RDP/VNC) */
    onclipboard?: (stream: InputStream, mimetype: string) => void;
    /** Remote file delivery (SFTP download / RDP drive read-back) */
    onfile?: (stream: InputStream, filename: string, mimetype: string) => void;
    /** Remote filesystem object available (SSH=SFTP / RDP=drive; §15 file browser entry point) */
    onfilesystem?: (object: GuacamoleObject, name: string) => void;
    onerror?: (status: GuacamoleStatus) => void;
    onstatechange?: (state: number) => void;
  }

  /** Ack/error codes (0x0000 success family, aligned with the guacd protocol; key set matches 1.5.0) */
  export interface Status {
    Code: Record<
      | 'SUCCESS'
      | 'UNSUPPORTED'
      | 'SERVER_ERROR'
      | 'SERVER_BUSY'
      | 'UPSTREAM_TIMEOUT'
      | 'UPSTREAM_ERROR'
      | 'RESOURCE_NOT_FOUND'
      | 'RESOURCE_CONFLICT'
      | 'RESOURCE_CLOSED'
      | 'UPSTREAM_NOT_FOUND'
      | 'UPSTREAM_UNAVAILABLE'
      | 'SESSION_CONFLICT'
      | 'SESSION_TIMEOUT'
      | 'SESSION_CLOSED'
      | 'CLIENT_BAD_REQUEST'
      | 'CLIENT_UNAUTHORIZED'
      | 'CLIENT_FORBIDDEN'
      | 'CLIENT_TIMEOUT',
      number
    >;
  }

  const Guacamole: {
    WebSocketTunnel: typeof WebSocketTunnel;
    Mouse: typeof Mouse;
    Keyboard: typeof Keyboard;
    Touchscreen: typeof Touchscreen;
    Client: typeof Client;
    BlobWriter: typeof BlobWriter;
    GuacamoleObject: typeof GuacamoleObject;
    SessionRecording: typeof SessionRecording;
    Tunnel: { State: { CONNECTING: 0; OPEN: 1; CLOSED: 2; UNSTABLE: 3 } };
    Parser: typeof Parser;
    Status: Status;
  };
  export default Guacamole;
}
