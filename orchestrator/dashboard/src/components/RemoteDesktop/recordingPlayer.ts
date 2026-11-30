/**
 * Session recording playback wrapper (design §16 "Playback", shared module).
 *
 * SessionRecording is built into guacamole-common-js (zero new dependencies):
 * constructing it parses the recording source — the format is a raw
 * Guacamole instruction stream, with non-sync instructions accumulating and
 * `sync,<millisecond timestamp>;` closing a frame; playback positions are
 * relative to the first frame's timestamp. This adds a minimal state machine
 * (load/error/duration/playing state/position), turning the callback-based
 * API into something a panel can render directly; the React component only
 * handles the view.
 *
 * Upstream bug (verified in 1.5.0 dist): SessionRecording's direct-Blob
 * branch hands an unassigned recordingBlob to the parser (missing the
 * `recordingBlob = source` line) and throws TypeError on construction; there
 * is no newer npm version to upgrade to. Workaround: BlobRecordingTunnel
 * converts the Blob into a tunnel source — after connect(), the official
 * Parser parses the recording text and feeds each instruction to the
 * oninstruction that SessionRecording takes over, then sends CLOSED when
 * done. This is the same tunnel branch the official player uses for
 * streaming playback, so behavior is guaranteed; the recordingBlob needed
 * for seek/play is rebuilt by SessionRecording itself from the instruction
 * stream, bypassing the broken branch.
 *
 * Permissions and scope: playback is purely local to the browser (blob
 * parsing + canvas drawing), never goes through the gateway and has no
 * injection surface; retrieval permissions and audit live in the recordings
 * API (desktop:view, desktop.recording_download).
 */
import Guacamole from 'guacamole-common-js';
import type { RecordingTunnelSource } from 'guacamole-common-js';

/**
 * Read-only playback tunnel: feeds a recording Blob to SessionRecording
 * (duck-typed to satisfy RecordingTunnelSource; SessionRecording owns the
 * lifecycle — it sets oninstruction/onerror/onstatechange at construction
 * and calls disconnect on abort). Exported for tests and future reuse by the
 * second consumer (the official entry that bypasses the upstream bug).
 */
export class BlobRecordingTunnel implements RecordingTunnelSource {
  oninstruction?: (opcode: string, args: string[]) => void;

  onerror?: (status: { message: string }) => void;

  onstatechange?: (state: number) => void;

  private closed = false;

  constructor(private readonly blob: Blob) {}

  /** Read the whole text (FileReader: jsdom's Blob has no text(); either works in browsers) */
  private readText(): Promise<string> {
    return new Promise((resolve, reject) => {
      const reader = new FileReader();
      reader.onload = () => resolve(String(reader.result));
      reader.onerror = () => reject(reader.error ?? new Error('录像读取失败')); // i18n-keep
      reader.readAsText(this.blob);
    });
  }

  connect(): void {
    this.readText()
      .then((text) => {
        if (this.closed) {
          return;
        }
        const parser = new Guacamole.Parser();
        parser.oninstruction = (opcode, args) => this.oninstruction?.(opcode, args);
        try {
          parser.receive(text);
        } catch (e) {
          // Report parse errors through the tunnel error channel
          // (SessionRecording sets errorEncountered, so a later CLOSED is no
          // longer treated as a successful load)
          this.onerror?.({ message: e instanceof Error ? e.message : String(e) });
          return;
        }
        this.onstatechange?.(Guacamole.Tunnel.State.CLOSED);
      })
      .catch((e: unknown) => {
        if (!this.closed) {
          this.onerror?.({ message: e instanceof Error ? e.message : '录像读取失败' }); // i18n-keep
        }
      });
  }

  sendMessage(): void {
    // Playback tunnel is inbound-only
  }

  disconnect(): void {
    this.closed = true;
  }
}

export interface RecordingPlayerEvents {
  /** Parsing done: duration ready, display can be mounted and play/seek used */
  onReady?: (durationMs: number) => void;
  /** Parsing failed (invalid instruction stream, etc.), playback unavailable */
  onError?: (message: string) => void;
  /** Position change (both frame-advance during play and seek come here, in ms) */
  onPosition?: (positionMs: number) => void;
  /** Play/pause toggle (including the automatic pause at the end) */
  onPlayingChange?: (playing: boolean) => void;
  /**
   * Display resolution determined/changed (fires after the size instruction
   * settles through the display task queue; resolution may not be settled at
   * onReady, so adaptive scaling follows this event)
   */
  onDisplayResize?: (width: number, height: number) => void;
}

export interface RecordingPlayer {
  /** Display element (canvas container div), mounted into the DOM by the caller */
  element: HTMLElement;
  play(): void;
  pause(): void;
  toggle(): void;
  /** Seek to a position (milliseconds, clamped to [0, duration]) */
  seek(positionMs: number): void;
  /** Scale display to the recording resolution (1 = native; display size only) */
  scale(factor: number): void;
  /** Recording display resolution (set by the size instruction; 0 before parsing completes) */
  displaySize(): { width: number; height: number };
  isPlaying(): boolean;
  getPosition(): number;
  getDuration(): number;
  /** Stop playback and abort further parsing; the instance must not be used afterwards */
  dispose(): void;
}

export function createRecordingPlayer(
  blob: Blob,
  events: RecordingPlayerEvents = {},
): RecordingPlayer {
  // Blobs go through the tunnel adapter (the direct-Blob branch is buggy in 1.5.0, see header)
  const recording = new Guacamole.SessionRecording(new BlobRecordingTunnel(blob));
  recording.onload = () => events.onReady?.(recording.getDuration());
  recording.onerror = (message) => events.onError?.(message || '录像解析失败'); // i18n-keep
  recording.onseek = (position) => events.onPosition?.(position);
  recording.onplay = () => events.onPlayingChange?.(true);
  recording.onpause = () => events.onPlayingChange?.(false);
  const display = recording.getDisplay();
  display.onresize = (width, height) => events.onDisplayResize?.(width, height);
  // Tunnel sources don't feed data automatically: connect() triggers the
  // adapter's parsing and load (same timing as the official player)
  recording.connect();
  return {
    element: display.getElement(),
    play: () => recording.play(),
    pause: () => recording.pause(),
    toggle: () => (recording.isPlaying() ? recording.pause() : recording.play()),
    seek: (positionMs) => {
      const duration = recording.getDuration();
      recording.seek(Math.max(0, Math.min(positionMs, duration)));
    },
    scale: (factor) => display.scale(factor),
    displaySize: () => ({ width: display.getWidth(), height: display.getHeight() }),
    isPlaying: () => recording.isPlaying(),
    getPosition: () => recording.getPosition(),
    getDuration: () => recording.getDuration(),
    dispose: () => {
      recording.pause();
      recording.abort();
    },
  };
}

/** milliseconds → mm:ss (recording progress display format) */
export function formatRecordingTime(ms: number): string {
  const total = Number.isFinite(ms) && ms > 0 ? Math.floor(ms / 1000) : 0;
  const m = Math.floor(total / 60);
  const s = total % 60;
  return `${String(m).padStart(2, '0')}:${String(s).padStart(2, '0')}`;
}
