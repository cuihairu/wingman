/**
 * Recording playback panel component tests.
 *
 * recordingPlayer (the real SessionRecording wrapper) is mocked — the underlying parser/state machine
 * is covered by recordingPlayer.test.ts with the real library and sample recordings; here we test only
 * the component itself: loading/error/ready states, control bar wiring, retry, and close cleanup.
 */
import { fireEvent, render, screen, waitFor } from '@testing-library/react';
// jest-dom matcher types are only pulled in via an explicit import (tests/ uses tsconfig.jest
// types; test files under src/ do not pick up that configuration)
import '@testing-library/jest-dom';
import RemoteRecordingPlayer from './RemoteRecordingPlayer';
import { createRecordingPlayer } from './recordingPlayer';
import type { RecordingPlayer, RecordingPlayerEvents } from './recordingPlayer';

jest.mock('./recordingPlayer', () => {
  const actual = jest.requireActual('./recordingPlayer');
  return { ...actual, createRecordingPlayer: jest.fn() };
});

const MockedCreate = createRecordingPlayer as jest.MockedFunction<typeof createRecordingPlayer>;

/** Build a fake player and capture event handlers (tests dispatch onReady etc. manually) */
function makeFakePlayer(overrides: Partial<RecordingPlayer> = {}) {
  // events has a default parameter → typed optional (|undefined); assert non-null on read
  const players: Array<{ events: RecordingPlayerEvents | undefined }> = [];
  const fake: RecordingPlayer = {
    element: document.createElement('div'),
    play: jest.fn(),
    pause: jest.fn(),
    toggle: jest.fn(),
    seek: jest.fn(),
    scale: jest.fn(),
    displaySize: jest.fn(() => ({ width: 1280, height: 720 })),
    isPlaying: jest.fn(() => false),
    getPosition: jest.fn(() => 0),
    getDuration: jest.fn(() => 4400),
    dispose: jest.fn(),
    ...overrides,
  };
  MockedCreate.mockImplementation((_blob, events) => {
    players.push({ events });
    return fake;
  });
  return {
    fake,
    events: () => players[players.length - 1]!.events!,
    createdCount: () => players.length,
  };
}

describe('RemoteRecordingPlayer', () => {
  beforeEach(() => {
    MockedCreate.mockReset();
  });

  it('does not load while closed (open=false triggers neither load nor player creation)', () => {
    const load = jest.fn(() => Promise.resolve(new Blob(['x'])));
    render(<RemoteRecordingPlayer open={false} name="a.mjs" load={load} onClose={() => {}} />);
    expect(load).not.toHaveBeenCalled();
    expect(MockedCreate).not.toHaveBeenCalled();
  });

  it('shows a loading hint when opened, mounts the video and shows duration/controls after onReady', async () => {
    const h = makeFakePlayer();
    const load = jest.fn(() => Promise.resolve(new Blob(['rec-bytes'])));
    const onClose = jest.fn();
    render(<RemoteRecordingPlayer open name="agent-1.mjs" load={load} onClose={onClose} />);

    expect(screen.getByText('正在加载录像…')).toBeInTheDocument(); // i18n-keep: loading hint from src/components/RemoteDesktop/RemoteRecordingPlayer.tsx
    expect(screen.getByText('回放：agent-1.mjs')).toBeInTheDocument(); // i18n-keep: title from src/components/RemoteDesktop/RemoteRecordingPlayer.tsx

    await waitFor(() => expect(MockedCreate).toHaveBeenCalled());
    // The player receives exactly the Blob returned by load
    const blob = MockedCreate.mock.calls[0][0] as Blob;
    expect(blob.size).toBeGreaterThan(0);
    h.events().onReady?.(4400);

    await waitFor(() =>
      expect(screen.getByTestId('remote-recording-stage')).toContainElement(h.fake.element),
    );
    expect(screen.getByText('00:00 / 00:04')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: '播放' })).toBeEnabled(); // i18n-keep: aria-label from src/components/RemoteDesktop/RemoteRecordingPlayer.tsx
    // Loading hint is removed once ready
    expect(screen.queryByText('正在加载录像…')).not.toBeInTheDocument(); // i18n-keep: loading hint from src/components/RemoteDesktop/RemoteRecordingPlayer.tsx
  });

  it('play/pause button calls toggle; playing state flows back via events (icon/aria-label switches)', async () => {
    const h = makeFakePlayer();
    render(
      <RemoteRecordingPlayer
        open
        name="a.mjs"
        load={() => Promise.resolve(new Blob(['x']))}
        onClose={() => {}}
      />,
    );
    await waitFor(() => expect(MockedCreate).toHaveBeenCalled());
    h.events().onReady?.(4400);
    const btn = await screen.findByRole('button', { name: '播放' }); // i18n-keep: aria-label from src/components/RemoteDesktop/RemoteRecordingPlayer.tsx

    fireEvent.click(btn);
    expect(h.fake.toggle).toHaveBeenCalledTimes(1);
    // Playing state is not guessed locally — it flows back from onPlayingChange
    h.events().onPlayingChange?.(true);
    expect(await screen.findByRole('button', { name: '暂停' })).toBeInTheDocument(); // i18n-keep: aria-label from src/components/RemoteDesktop/RemoteRecordingPlayer.tsx

    h.events().onPlayingChange?.(false);
    expect(await screen.findByRole('button', { name: '播放' })).toBeInTheDocument(); // i18n-keep: aria-label from src/components/RemoteDesktop/RemoteRecordingPlayer.tsx
  });

  it('position events drive the progress bar and time text (no manual advancement)', async () => {
    const h = makeFakePlayer();
    render(
      <RemoteRecordingPlayer
        open
        name="a.mjs"
        load={() => Promise.resolve(new Blob(['x']))}
        onClose={() => {}}
      />,
    );
    await waitFor(() => expect(MockedCreate).toHaveBeenCalled());
    h.events().onReady?.(4400);
    h.events().onPosition?.(1300);

    expect(await screen.findByText('00:01 / 00:04')).toBeInTheDocument();
    const slider = screen.getByRole('slider');
    expect(slider).toHaveAttribute('aria-valuenow', '1300');
    expect(slider).toHaveAttribute('aria-valuemax', '4400');
  });

  it('load failure shows an error and retry; retry re-runs load → a fresh player', async () => {
    const load = jest
      .fn()
      .mockRejectedValueOnce(new Error('network error'))
      .mockResolvedValueOnce(new Blob(['x']));
    const h = makeFakePlayer();
    render(<RemoteRecordingPlayer open name="a.mjs" load={load} onClose={() => {}} />);

    expect(await screen.findByText('录像无法回放')).toBeInTheDocument(); // i18n-keep: error title from src/components/RemoteDesktop/RemoteRecordingPlayer.tsx
    expect(screen.getByText('network error')).toBeInTheDocument();

    fireEvent.click(screen.getByText('重试')); // i18n-keep: retry button from src/components/RemoteDesktop/RemoteRecordingPlayer.tsx
    // dispose must not be called during the first failure (no player created yet)
    expect(h.fake.dispose).not.toHaveBeenCalled();
    await waitFor(() => expect(load).toHaveBeenCalledTimes(2));
    await waitFor(() => expect(MockedCreate).toHaveBeenCalledTimes(1));
    h.events().onReady?.(4400);
    expect(await screen.findByText('00:00 / 00:04')).toBeInTheDocument();
  });

  it('underlying parse errors (onError) also enter the error state', async () => {
    const h = makeFakePlayer();
    render(
      <RemoteRecordingPlayer
        open
        name="a.mjs"
        load={() => Promise.resolve(new Blob(['x']))}
        onClose={() => {}}
      />,
    );
    await waitFor(() => expect(MockedCreate).toHaveBeenCalled());
    h.events().onError?.('Non-numeric character in element length.');
    expect(await screen.findByText('录像无法回放')).toBeInTheDocument(); // i18n-keep: error title from src/components/RemoteDesktop/RemoteRecordingPlayer.tsx
    expect(screen.getByText('Non-numeric character in element length.')).toBeInTheDocument();
  });

  it('close and unmount both dispose the player and clear the video mount point', async () => {
    const h = makeFakePlayer();
    const onClose = jest.fn();
    const props = {
      name: 'a.mjs',
      load: () => Promise.resolve(new Blob(['x'])),
      onClose,
    };
    const view = render(<RemoteRecordingPlayer open {...props} />);
    await waitFor(() => expect(MockedCreate).toHaveBeenCalled());
    h.events().onReady?.(4400);
    await waitFor(() =>
      expect(screen.getByTestId('remote-recording-stage')).toContainElement(h.fake.element),
    );

    // antd inserts a space into the two-character Chinese close-button label // i18n-keep
    fireEvent.click(screen.getByText('关 闭')); // i18n-keep: close button from src/components/RemoteDesktop/RemoteRecordingPlayer.tsx
    expect(onClose).toHaveBeenCalledTimes(1);

    // Parent sets open=false on onClose → effect cleanup: dispose + detach video
    view.rerender(<RemoteRecordingPlayer open={false} {...props} />);
    await waitFor(() => expect(h.fake.dispose).toHaveBeenCalledTimes(1));
    expect(screen.queryByTestId('remote-recording-stage')).not.toBeInTheDocument();
    view.unmount();
  });

  it('reopen with a new name: old player disposed, new load fetches a new Blob', async () => {
    const h = makeFakePlayer();
    const { rerender } = render(
      <RemoteRecordingPlayer
        open
        name="a.mjs"
        load={() => Promise.resolve(new Blob(['first']))}
        onClose={() => {}}
      />,
    );
    await waitFor(() => expect(MockedCreate).toHaveBeenCalledTimes(1));
    h.events().onReady?.(4400);

    rerender(
      <RemoteRecordingPlayer
        open
        name="b.mjs"
        load={() => Promise.resolve(new Blob(['second']))}
        onClose={() => {}}
      />,
    );
    await waitFor(() => expect(MockedCreate).toHaveBeenCalledTimes(2));
    expect(h.fake.dispose).toHaveBeenCalledTimes(1);
    expect(await screen.findByText('回放：b.mjs')).toBeInTheDocument(); // i18n-keep: title from src/components/RemoteDesktop/RemoteRecordingPlayer.tsx
  });

  it('fitScale: scales proportionally to stage size when ready (jsdom has no layout; stub client area)', async () => {
    // displaySize varies: simulate "resolution not settled → settled"
    let dims = { width: 0, height: 0 };
    const h = makeFakePlayer({ displaySize: () => dims });
    render(
      <RemoteRecordingPlayer
        open
        name="a.mjs"
        load={() => Promise.resolve(new Blob(['x']))}
        onClose={() => {}}
      />,
    );
    await waitFor(() => expect(MockedCreate).toHaveBeenCalled());
    // Modal content renders into a body portal: query with screen (not in container)
    const stage = screen.getByTestId('remote-recording-stage');
    Object.defineProperty(stage, 'clientWidth', { value: 640, configurable: true });
    Object.defineProperty(stage, 'clientHeight', { value: 480, configurable: true });

    // Do not scale while the resolution is unknown (width=0)
    h.events().onDisplayResize?.(0, 0);
    expect(h.fake.scale).not.toHaveBeenCalled();

    // Resolution-settled event triggers fitting: 1280x720 → min(640/1280, 480/720) = 0.5
    dims = { width: 1280, height: 720 };
    h.events().onDisplayResize?.(1280, 720);
    await waitFor(() => expect(h.fake.scale).toHaveBeenCalledWith(expect.closeTo(0.5)));
  });
});
