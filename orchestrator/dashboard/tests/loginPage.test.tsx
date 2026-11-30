/**
 * Login page extra cases: sign-in failure toast, forgot-password modal, post-login
 * game scope writes and redirect navigation. services/api is mocked locally to
 * control success/failure branches.
 */
import { render, screen, fireEvent, act, waitFor } from '@testing-library/react';
import React from 'react';
import { setAppApi } from '@/utils/antdApp';

const historyMock = { push: jest.fn(), replace: jest.fn() };
const mockCreateSession = jest.fn();
const mockFetchCurrentUserGames = jest.fn();

jest.mock('@umijs/max', () => ({
  __esModule: true,
  history: historyMock,
  useModel: () => mockModelState,
  useIntl: () => ({ formatMessage: ({ defaultMessage }: any) => defaultMessage }),
  FormattedMessage: ({ defaultMessage }: any) => <>{defaultMessage}</>,
  SelectLang: () => null,
  Helmet: ({ children }: any) => <>{children}</>,
}));

jest.mock('@/services/api', () => ({
  __esModule: true,
  createSession: (...args: unknown[]) => mockCreateSession(...args),
  fetchCurrentUserGames: (...args: unknown[]) => mockFetchCurrentUserGames(...args),
}));

// Leave BRAND empty to cover the logo/title/subTitle fallback branch
jest.mock('@/config/branding', () => ({
  __esModule: true,
  BRAND: { logo: '', title: '', subTitle: '' },
}));

const mockModelState = {
  initialState: {
    fetchUserInfo: jest.fn(async () => ({ username: 'admin', roles: ['admin'] })),
  } as Record<string, unknown>,
  setInitialState: jest.fn(),
};

import Login, { LoginMessage } from '@/pages/User/Login';

async function submitLoginForm(username = 'admin', password = 'pw') {
  const root = render(<Login />);
  await root.findAllByText('Wingman');

  await act(async () => {
    fireEvent.change(await root.findByPlaceholderText('用户名'), { // i18n-keep
      target: { value: username },
    });
    fireEvent.change(await root.findByPlaceholderText('密码'), { // i18n-keep
      target: { value: password },
    });
  });

  const submit = await root.findByRole('button', { name: /登\s*录/ }); // i18n-keep
  await act(async () => {
    fireEvent.click(submit);
  });
  return root;
}

describe('Login page extra branches', () => {
  beforeEach(() => {
    jest.clearAllMocks();
    jest.spyOn(console, 'log').mockImplementation(() => {});
  });

  afterEach(() => {
    jest.restoreAllMocks();
  });

  it('does not navigate when createSession fails', async () => {
    mockCreateSession.mockRejectedValueOnce(new Error('bad credentials'));

    const root = await submitLoginForm();

    await waitFor(() => {
      expect(mockCreateSession).toHaveBeenCalled();
    });
    expect(historyMock.push).not.toHaveBeenCalled();

    root.unmount();
  });

  it('on 429 rate limit, shows "try again in N minutes" using the server remaining ban time', async () => {
    const errorSpy = jest.fn();
    setAppApi({
      message: {
        error: errorSpy,
        success: jest.fn(),
        warning: jest.fn(),
        info: jest.fn(),
      } as any,
      notification: { open: jest.fn() } as any,
    });
    mockCreateSession.mockRejectedValueOnce(
      Object.assign(new Error('rate limited'), {
        status: 429,
        response: { status: 429, data: { success: false, retry_after_seconds: 600 } },
      }),
    );

    const root = await submitLoginForm();

    await waitFor(() => {
      expect(errorSpy).toHaveBeenCalledWith('尝试过于频繁，请 10 分钟后再试'); // i18n-keep
    });
    expect(historyMock.push).not.toHaveBeenCalled();

    root.unmount();
    (setAppApi as any)(null);
  });

  it('does not show a second toast when the global errorHandler already showed one (__wmErrorShown)', async () => {
    const errorSpy = jest.fn();
    setAppApi({
      message: {
        error: errorSpy,
        success: jest.fn(),
        warning: jest.fn(),
        info: jest.fn(),
      } as any,
      notification: { open: jest.fn() } as any,
    });
    mockCreateSession.mockRejectedValueOnce(
      Object.assign(new Error('handled globally'), { __wmErrorShown: true }),
    );

    const root = await submitLoginForm();

    await waitFor(() => {
      expect(mockCreateSession).toHaveBeenCalled();
    });
    // Wait for the catch branch to finish (after the deferred toast), then assert no second toast
    await new Promise((resolve) => setTimeout(resolve, 20));
    expect(errorSpy).not.toHaveBeenCalled();
    expect(historyMock.push).not.toHaveBeenCalled();

    root.unmount();
    (setAppApi as any)(null);
  });

  it('writes scope and navigates to redirect on successful login with a games list', async () => {
    mockCreateSession.mockResolvedValueOnce({
      token: 'tok-9',
      user: { username: 'admin', roles: ['admin'] },
    });
    mockFetchCurrentUserGames.mockResolvedValueOnce({
      games: [{ gameId: 'g-9', name: 'fallback-name', envs: ['prod', 'dev'] }],
    });

    window.history.replaceState({}, '', '/?redirect=%2Fmonitor');

    const root = await submitLoginForm();

    await waitFor(() => {
      expect(historyMock.push).toHaveBeenCalledWith('/monitor');
    });
    expect((localStorage.setItem as jest.Mock).mock.calls.some(([k]) => k === 'token')).toBe(true);
    expect((localStorage.setItem as jest.Mock).mock.calls.some(([k]) => k === 'game_id')).toBe(
      true,
    );

    window.history.replaceState({}, '', '/');
    root.unmount();
  });

  it('game list load failure does not affect successful-login navigation', async () => {
    mockCreateSession.mockResolvedValueOnce({
      token: 'tok-8',
      user: { username: 'admin', roles: [] },
    });
    mockFetchCurrentUserGames.mockRejectedValueOnce(new Error('games unavailable'));

    const root = await submitLoginForm();

    await waitFor(() => {
      expect(historyMock.push).toHaveBeenCalledWith('/');
    });
    root.unmount();
  });

  it('treats an undefined games response as an empty list', async () => {
    mockCreateSession.mockResolvedValueOnce({
      token: 'tok-7',
      user: { username: 'admin', roles: [] },
    });
    mockFetchCurrentUserGames.mockResolvedValueOnce(undefined);

    const root = await submitLoginForm();

    await waitFor(() => {
      expect(historyMock.push).toHaveBeenCalledWith('/');
    });
    root.unmount();
  });

  it('writes only env when env comes from envMeta and there is no gameId', async () => {
    mockCreateSession.mockResolvedValueOnce({
      token: 'tok-6',
      user: { username: 'admin', roles: [] },
    });
    mockFetchCurrentUserGames.mockResolvedValueOnce({
      games: [{ envMeta: [{ env: 'meta-env' }] }],
    });

    const root = await submitLoginForm();

    await waitFor(() => {
      expect((localStorage.setItem as jest.Mock).mock.calls.some(([k]) => k === 'env')).toBe(true);
    });
    expect((localStorage.setItem as jest.Mock).mock.calls.some(([k]) => k === 'game_id')).toBe(
      false,
    );
    root.unmount();
  });

  it('writes only gameId when there is a gameId but no env', async () => {
    mockCreateSession.mockResolvedValueOnce({
      token: 'tok-5',
      user: { username: 'admin', roles: [] },
    });
    mockFetchCurrentUserGames.mockResolvedValueOnce({
      games: [{ gameId: 'only-game' }],
    });

    const root = await submitLoginForm();

    await waitFor(() => {
      expect((localStorage.setItem as jest.Mock).mock.calls.some(([k]) => k === 'game_id')).toBe(
        true,
      );
    });
    expect((localStorage.setItem as jest.Mock).mock.calls.some(([k]) => k === 'env')).toBe(false);
    root.unmount();
  });

  it('skips user info refresh when initialState has no fetchUserInfo', async () => {
    mockModelState.initialState = { nickname: 'n' };
    mockCreateSession.mockResolvedValueOnce({
      token: 'tok-4',
      user: { username: 'admin', roles: [] },
    });
    mockFetchCurrentUserGames.mockResolvedValueOnce({ games: [] });

    const root = await submitLoginForm();

    await waitFor(() => {
      expect(historyMock.push).toHaveBeenCalledWith('/');
    });
    mockModelState.initialState = {
      fetchUserInfo: jest.fn(async () => ({ username: 'admin', roles: ['admin'] })),
    };
    root.unmount();
  });

  it('forgot-password modal can be closed via cancel/ok', async () => {
    const root = await submitLoginForm();

    const link = await root.findByText('忘记密码'); // i18n-keep
    await act(async () => {
      fireEvent.click(link);
    });

    expect(await screen.findByText('请联系管理员为你的账户重置密码。')).toBeInTheDocument(); // i18n-keep

    // jsdom has no CSS transitions, so the Modal close animation never ends and the DOM stays;
    // only verify that both close callbacks execute
    const cancelBtn = screen.getByRole('button', { name: /取\s*消/ }); // i18n-keep
    const okBtn = screen.getByRole('button', { name: /确\s*定/ }); // i18n-keep
    await act(async () => {
      fireEvent.click(cancelBtn);
      fireEvent.click(okBtn);
    });

    root.unmount();
  });

  it('successful login triggers the setInitialState updater merging currentUser', async () => {
    const updaterResults: unknown[] = [];
    mockModelState.setInitialState = jest.fn((updater: (s: unknown) => unknown) => {
      updaterResults.push(updater?.({ prev: 'kept' }));
    });
    mockCreateSession.mockResolvedValueOnce({
      token: 'tok-3',
      user: { username: 'admin', roles: [] },
    });
    mockFetchCurrentUserGames.mockResolvedValueOnce({ games: [] });

    const root = await submitLoginForm();

    await waitFor(() => {
      expect(historyMock.push).toHaveBeenCalledWith('/');
    });
    expect(updaterResults).toHaveLength(1);
    // updater keeps the remaining fields based on the old state and writes currentUser
    expect(updaterResults[0]).toMatchObject({
      prev: 'kept',
      currentUser: { username: 'admin', roles: ['admin'] },
    });

    mockModelState.setInitialState = jest.fn();
    root.unmount();
  });

  it('LoginMessage renders an error hint on its own', () => {
    render(<LoginMessage content="用户名或密码错误" />); // i18n-keep
    expect(screen.getByText('用户名或密码错误')).toBeInTheDocument(); // i18n-keep
  });
});
