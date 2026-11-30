/**
 * Remote desktop error classification and degradation tests (split from index.test.tsx):
 * classifyRemoteError four-way classification + RemoteErrorNotice rendering.
 * guacamole-common-js is fully mocked (jsdom has no real WS).
 */
import { fireEvent, render } from '@testing-library/react';
import React from 'react';
import { classifyRemoteError, RemoteErrorNotice } from './index';

jest.mock('@/services/remote', () => ({
  createRemoteTicket: jest.fn(),
  guacamoleWSPath: jest.fn(() => 'ws://host/api/remote/guacamole'),
}));

jest.mock('guacamole-common-js', () => {
  const m = require('./index.testMocks');
  return { __esModule: true, default: m.mocks, ...m.mocks };
});

beforeEach(() => {
  jest.clearAllMocks();
});


describe('classifyRemoteError', () => {
  it('permission errors are not retryable', () => {
    const info = classifyRemoteError('desktop:control permission required for control mode');
    expect(info.kind).toBe('permission');
    expect(info.retryable).toBe(false);
    expect(classifyRemoteError('Forbidden').kind).toBe('permission');
  });

  it('unconfigured errors are not retryable and preserve the backend hint verbatim', () => {
    const info = classifyRemoteError('session recording not configured (set WINGMAN_...)');
    expect(info.kind).toBe('unconfigured');
    expect(info.retryable).toBe(false);
    expect(info.detail).toContain('WINGMAN_');
    expect(classifyRemoteError('guacamole daemon unavailable').kind).toBe('unconfigured');
  });

  it('disconnected errors are retryable', () => {
    expect(classifyRemoteError('桌面会话异常断开，请重新打开')).toMatchObject({ // i18n-keep: error from src/components/RemoteDesktop/useGuacamoleSession.ts
      kind: 'disconnected',
      retryable: true,
    });
    expect(classifyRemoteError('tunnel closed').kind).toBe('disconnected');
  });

  it('unknown errors are retryable; empty input falls back to default text', () => {
    expect(classifyRemoteError('something odd')).toMatchObject({
      kind: 'unknown',
      retryable: true,
    });
    const empty = classifyRemoteError('');
    expect(empty.detail).toBe('桌面连接失败'); // i18n-keep: fallback from src/components/RemoteDesktop/RemoteErrorNotice.tsx
    expect(classifyRemoteError('   ').title).toBe('桌面连接失败'); // i18n-keep: fallback from src/components/RemoteDesktop/RemoteErrorNotice.tsx
  });

  it('every kind has a non-empty detail fallback when the raw message is empty', () => {
    // Classification uses keywords; an empty raw message falls back to detail — assert no undefined/blank
    for (const kind of ['permission', 'not configured', 'disconnect', 'unknown']) {
      const info = classifyRemoteError(kind);
      expect(info.detail.trim().length).toBeGreaterThan(0);
    }
  });
});

describe('RemoteErrorNotice', () => {
  it('renders nothing for an empty error', () => {
    const { container } = render(<RemoteErrorNotice error="" />);
    expect(container.firstChild).toBeNull();
  });

  it('permission error has no retry button', () => {
    const onRetry = jest.fn();
    const { getByTestId, queryByText } = render(
      <RemoteErrorNotice error="permission required" onRetry={onRetry} />,
    );
    expect(getByTestId('remote-error-notice')).toBeTruthy();
    expect(queryByText('重试')).toBeNull(); // i18n-keep: retry button from src/components/RemoteDesktop/RemoteErrorNotice.tsx
  });

  it('disconnected error with onRetry renders a clickable retry button', () => {
    const onRetry = jest.fn();
    const { getByText } = render(<RemoteErrorNotice error="session disconnected" onRetry={onRetry} />);
    fireEvent.click(getByText('重试')); // i18n-keep: retry button from src/components/RemoteDesktop/RemoteErrorNotice.tsx
    expect(onRetry).toHaveBeenCalled();
  });

  it('renders no retry button when onRetry is absent', () => {
    const { queryByText, getByTestId } = render(<RemoteErrorNotice error="unknown error" />);
    expect(getByTestId('remote-error-notice')).toBeTruthy();
    expect(queryByText('重试')).toBeNull(); // i18n-keep: retry button from src/components/RemoteDesktop/RemoteErrorNotice.tsx
  });
});

// ---------- Main panel ----------
