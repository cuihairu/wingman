/**
 * requestErrorConfig: 429 rate-limit text (with server-supplied remaining minutes),
 * global silence for login 401s (the login page shows its own message), and the
 * __wmErrorShown marker on payloads so callers can avoid a second toast.
 */
import { waitFor } from '@testing-library/react';

const historyMock = { push: jest.fn(), replace: jest.fn(), location: { pathname: '/x' } };
jest.mock('@umijs/max', () => ({
  __esModule: true,
  history: historyMock,
}));

const mockMessage = {
  error: jest.fn(),
  warning: jest.fn(),
  info: jest.fn(),
  success: jest.fn(),
};
jest.mock('@/utils/antdApp', () => ({
  __esModule: true,
  getMessage: () => mockMessage,
  getNotification: () => ({ open: jest.fn() }),
}));

import { errorConfig } from '@/requestErrorConfig';

// eslint-disable-next-line @typescript-eslint/no-explicit-any
const errorHandler = (errorConfig as any).errorConfig.errorHandler;

// Mimics the REST error shape thrown by umi request: error.response.{status, data, config.url}
function restError(status: number, data: any, url?: string) {
  return {
    response: {
      status,
      data,
      ...(url ? { config: { url } } : {}),
    },
  };
}

describe('requestErrorConfig errorHandler', () => {
  beforeEach(() => {
    jest.clearAllMocks();
  });

  it('429 with retry_after_seconds → "try again in N minutes" text and marked as shown', async () => {
    const err = restError(
      429,
      {
        success: false,
        error: 'Too many failed attempts. Please try again later.',
        retry_after_seconds: 130,
      },
      '/api/v1/auth/login',
    );

    errorHandler(err, {});

    await waitFor(() => {
      expect(mockMessage.error).toHaveBeenCalledTimes(1);
    });
    expect(mockMessage.error).toHaveBeenCalledWith('尝试过于频繁，请 3 分钟后再试'); // i18n-keep
    expect((err as any).__wmErrorShown).toBe(true);
    expect(historyMock.push).not.toHaveBeenCalled();
  });

  it('429 without retry_after_seconds → generic message with no minute count', async () => {
    errorHandler(restError(429, { success: false, error: 'Too many failed attempts.' }), {});

    await waitFor(() => {
      expect(mockMessage.error).toHaveBeenCalledWith('尝试过于频繁，请稍后再试'); // i18n-keep
    });
  });

  it('login request 401 is globally silent (the login page shows its own message, no "unauthorized" toast)', async () => {
    errorHandler(
      restError(401, { success: false, error: 'Invalid credentials' }, '/api/v1/auth/login'),
      {},
    );

    // Deferred toasts all use setTimeout(0); wait a tick to confirm none was shown
    await new Promise((resolve) => setTimeout(resolve, 10));
    expect(mockMessage.error).not.toHaveBeenCalled();
    expect(mockMessage.warning).not.toHaveBeenCalled();
  });

  it('non-login 401 keeps the existing clear-token + redirect-to-login behavior', async () => {
    errorHandler(restError(401, { success: false, error: 'unauthorized' }, '/api/v1/agents'), {});

    await waitFor(() => {
      expect(mockMessage.warning).toHaveBeenCalled();
    });
    expect(historyMock.push).toHaveBeenCalledWith('/user/login');
  });
});
