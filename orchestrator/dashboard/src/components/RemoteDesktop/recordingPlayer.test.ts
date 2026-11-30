/**
 * Recording playback wrapper tests (design §16 "Playback").
 *
 * Unlike other Guacamole tests in this repo, guacamole-common-js is not mocked:
 * a real SessionRecording parses deployments/guacd/recordings/sample-session.mjs
 * (produced by gen-sample-recording.js; recordings are raw instruction streams
 * framed by sync -- a format contract that cannot be mocked and must really be
 * parsed). jsdom has no canvas 2d implementation (getContext returns null and
 * Display/Layer construction crashes), so a no-op 2d context stub is installed
 * only for the size/rect/cfill/sync instruction path; no pixel assertions are
 * made (pixel correctness belongs to the browser canvas, not this wrapper).
 */
import fs from 'node:fs';
import path from 'node:path';
import Guacamole from 'guacamole-common-js';
import { BlobRecordingTunnel, createRecordingPlayer, formatRecordingTime } from './recordingPlayer';
import type { RecordingPlayerEvents } from './recordingPlayer';

/** Sample recording at the repo root deployments/guacd/recordings/ (12 frames x 400 ms, 1280x720) */
const SAMPLE_PATH = path.resolve(
  __dirname,
  '../../../../../deployments/guacd/recordings/sample-session.mjs',
);

/** No-op 2d context stub: all methods swallowed, properties writable (fillStyle etc.) */
function makeContextStub(canvas: HTMLCanvasElement): CanvasRenderingContext2D {
  // A Proxy trap's prop is string|symbol, so the target index type must be PropertyKey
  const target: Record<PropertyKey, unknown> = { canvas };
  return new Proxy(target, {
    get(t, prop) {
      if (prop in t) {
        return t[prop];
      }
      if (prop === 'measureText') {
        return () => ({ width: 0 });
      }
      if (
        prop === 'createLinearGradient' ||
        prop === 'createRadialGradient' ||
        prop === 'createPattern'
      ) {
        return () => ({ addColorStop: () => undefined });
      }
      if (prop === 'getImageData') {
        return () => ({ data: new Uint8ClampedArray(4) });
      }
      return () => undefined;
    },
    set(t, prop, value) {
      t[prop] = value;
      return true;
    },
  }) as unknown as CanvasRenderingContext2D;
}

beforeAll(() => {
  const original = HTMLCanvasElement.prototype.getContext;
  HTMLCanvasElement.prototype.getContext = function contextStub(this: HTMLCanvasElement) {
    return makeContextStub(this);
  } as unknown as typeof HTMLCanvasElement.prototype.getContext;
  (HTMLCanvasElement.prototype.getContext as unknown as { __original: unknown }).__original =
    original;
  // exportState serializes the frame via toDataURL; jsdom lacks it and floods the console
  const originalToDataURL = HTMLCanvasElement.prototype.toDataURL;
  HTMLCanvasElement.prototype.toDataURL = () => 'data:,';
  (HTMLCanvasElement.prototype as unknown as { __originalToDataURL: unknown }).__originalToDataURL =
    originalToDataURL;
});

afterAll(() => {
  HTMLCanvasElement.prototype.getContext = (
    HTMLCanvasElement.prototype.getContext as unknown as {
      __original: () => unknown;
    }
  ).__original as typeof HTMLCanvasElement.prototype.getContext;
  HTMLCanvasElement.prototype.toDataURL = (
    HTMLCanvasElement.prototype as unknown as {
      __originalToDataURL: () => string;
    }
  ).__originalToDataURL;
});

function sampleBlob(): Blob {
  return new Blob([fs.readFileSync(SAMPLE_PATH, 'utf8')], { type: 'text/plain' });
}

/** Real-timer polling (FileReader/parse callbacks run as macrotasks and cannot be awaited synchronously) */
async function until(cond: () => boolean, timeoutMs = 3000): Promise<void> {
  const start = Date.now();
  while (!cond()) {
    if (Date.now() - start > timeoutMs) {
      throw new Error('Timed out waiting for condition');
    }
    await new Promise((r) => {
      setTimeout(r, 10);
    });
  }
}

/**
 * Why fake timers are deprecated: jsdom FileReader does not complete under jest
 * fake clocks (frame replay uses async FileReader reads), so the playback state
 * machine tests use real timers -- the 400 ms frame gap is a real wait, with
 * until-based condition convergence rather than assumptions about total duration.
 */
interface PlayerHarness {
  player: ReturnType<typeof createRecordingPlayer>;
  onReady: jest.Mock;
  onError: jest.Mock;
  onPosition: jest.Mock;
  onPlayingChange: jest.Mock;
}

function makePlayer(blob: Blob, events: RecordingPlayerEvents = {}): PlayerHarness {
  const onReady = jest.fn();
  const onError = jest.fn();
  const onPosition = jest.fn();
  const onPlayingChange = jest.fn();
  const player = createRecordingPlayer(blob, {
    onReady,
    onError,
    onPosition,
    onPlayingChange,
    ...events,
  });
  return { player, onReady, onError, onPosition, onPlayingChange };
}

describe('sample recording parsing (real SessionRecording)', () => {
  it('parses 12 frames / 4400 ms duration / 1280x720 display with no errors', async () => {
    const { player, onReady, onError, onPosition } = makePlayer(sampleBlob());
    await until(() => onReady.mock.calls.length > 0);
    expect(onReady).toHaveBeenCalledWith(4400);
    expect(onError).not.toHaveBeenCalled();
    expect(player.getDuration()).toBe(4400);
    // Note: parsing only builds the frame table, it does not drive the display
    // (the size instruction reaches the display task queue only during the first
    // replay through Client), so displaySize assertions live in the seek test.
    // Apart from onprogress (not exposed by the wrapper), onPosition does not fire
    // during parsing -- position advances only via play/seek
    expect(onPosition).not.toHaveBeenCalled();
    expect(player.getPosition()).toBe(0);
    expect(player.isPlaying()).toBe(false);
    // The display element is ready (Display canvas container div)
    expect(player.element.tagName).toBe('DIV');
    expect(player.element.querySelectorAll('canvas').length).toBeGreaterThan(0);
  });

  it('fires onprogress once per sync during parsing (12 frames)', async () => {
    // onprogress is attached to SessionRecording (once per sync) and is not
    // exposed among wrapper events -- verify frame finalization directly on the
    // underlying instance (fed through the tunnel adapter)
    const recording = new Guacamole.SessionRecording(new BlobRecordingTunnel(sampleBlob()));
    const onprogress = jest.fn();
    recording.onprogress = onprogress;
    recording.connect();
    await until(() => recording.getDuration() === 4400);
    expect(onprogress).toHaveBeenCalledTimes(12);
    expect(onprogress).toHaveBeenLastCalledWith(4400, expect.any(Number));
  });

  it('1.5.0 direct-Blob branch is broken (upstream missing recordingBlob assignment): construction throws', () => {
    // Locks in the reason for the workaround: removing the tunnel adapter and
    // reverting to direct Blob input would make this test fail
    expect(() => {
      const recording = new Guacamole.SessionRecording(sampleBlob());
      recording.abort();
    }).toThrow();
  });
});

describe('invalid recordings', () => {
  it('non-instruction stream -> onError, not ready, position/duration stay 0', async () => {
    const { player, onReady, onError } = makePlayer(new Blob(['x.abc;']));
    await until(() => onError.mock.calls.length > 0);
    expect(onReady).not.toHaveBeenCalled();
    expect(onError).toHaveBeenCalledWith('Non-numeric character in element length.');
    expect(player.getDuration()).toBe(0);
    expect(player.getPosition()).toBe(0);
  });
});

describe('playback state machine (real clock)', () => {
  /** A parsed and ready player */
  async function makeReadyPlayer(): Promise<PlayerHarness> {
    const h = makePlayer(sampleBlob());
    await until(() => h.onReady.mock.calls.length > 0);
    return h;
  }

  it('play advances position (400 ms frame gap), pause holds, and playback auto-pauses at the end', async () => {
    const { player, onPlayingChange } = await makeReadyPlayer();
    player.play();
    expect(player.isPlaying()).toBe(true);
    expect(onPlayingChange).toHaveBeenCalledWith(true);

    // Pump to the second frame (>400 ms)
    await until(() => player.getPosition() >= 400);
    const at = player.getPosition();
    player.pause();
    expect(player.isPlaying()).toBe(false);
    expect(onPlayingChange).toHaveBeenLastCalledWith(false);

    // Position stays unchanged after pausing (frame scheduling has stopped)
    await new Promise((r) => {
      setTimeout(r, 700);
    });
    expect(player.getPosition()).toBe(at);

    // Resume to the end: auto-pause (last frame at 4400)
    player.play();
    await until(() => !player.isPlaying(), 10_000);
    expect(player.getPosition()).toBe(4400);
    expect(onPlayingChange).toHaveBeenLastCalledWith(false);
    // Calling play after the end has no frames to play and does not resurrect playback
    player.play();
    expect(player.isPlaying()).toBe(false);
  }, 15_000);

  it('seek snaps to the nearest frame, clamps to [0, duration], and resumes playback after a seek while playing', async () => {
    const { player } = await makeReadyPlayer();
    player.seek(2800);
    await until(() => player.getPosition() === 2800);
    expect(player.isPlaying()).toBe(false);
    // The first replay pushes the size instruction into the display task queue; the resolution is settled only now
    await until(() => player.displaySize().width > 0);
    expect(player.displaySize()).toEqual({ width: 1280, height: 720 });

    // Out-of-range clamping: > duration -> duration; < 0 -> 0
    player.seek(999_999);
    await until(() => player.getPosition() === 4400);
    player.seek(-5);
    await until(() => player.getPosition() === 0);

    // Seek while playing: playback state resumes and position advances past the seek target
    // (the first frame after resume advances with zero delay; exact intermediate values are
    // millisecond transients and are not asserted value-by-value)
    player.play();
    await until(() => player.isPlaying());
    player.seek(1200);
    await until(() => player.getPosition() >= 1200);
    await until(() => player.getPosition() > 1200, 10_000);
    player.dispose();
  }, 15_000);

  it('dispose stops playback and terminates further parsing', async () => {
    const { player } = await makeReadyPlayer();
    player.play();
    await until(() => player.isPlaying());
    player.dispose();
    expect(player.isPlaying()).toBe(false);
    const at = player.getPosition();
    await new Promise((r) => {
      setTimeout(r, 700);
    });
    expect(player.getPosition()).toBe(at);
  }, 15_000);
});

describe('formatRecordingTime', () => {
  it('milliseconds -> mm:ss, with non-finite/negative values treated as 0', () => {
    expect(formatRecordingTime(0)).toBe('00:00');
    expect(formatRecordingTime(4400)).toBe('00:04');
    expect(formatRecordingTime(61_000)).toBe('01:01');
    expect(formatRecordingTime(3_600_000)).toBe('60:00');
    expect(formatRecordingTime(-1)).toBe('00:00');
    expect(formatRecordingTime(Number.NaN)).toBe('00:00');
  });
});
