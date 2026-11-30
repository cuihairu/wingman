/**
 * rootContainer lifts the AntdApp provider to the site root: the layout:false login
 * page does not go through ProLayout's childrenRender, so if the provider were only
 * mounted there, getMessage() on the login page would always be undefined -- the
 * errorHandler and page catch toasts would all be silent.
 */
jest.mock('@umijs/max', () => ({
  __esModule: true,
  history: { push: jest.fn(), replace: jest.fn(), location: { pathname: '/' } },
  useModel: () => ({ initialState: undefined, setInitialState: jest.fn() }),
}));

jest.mock('@/services/api', () => ({
  __esModule: true,
  getMyPermissions: jest.fn(),
  getMyProfile: jest.fn(),
}));

jest.mock('@/components', () => ({
  __esModule: true,
  Footer: () => null,
  Question: () => null,
  SelectLang: () => null,
  AvatarDropdown: () => null,
  AvatarName: () => null,
}));

jest.mock('@/components/MessagesBell', () => ({ __esModule: true, default: () => null }));

import { render, waitFor } from '@testing-library/react';
import { rootContainer } from '@/app';
import { getMessage, getNotification, setAppApi } from '@/utils/antdApp';

describe('app rootContainer', () => {
  afterEach(() => {
    (setAppApi as any)(null);
  });

  it('mounts AntdApp at the site root and registers the message/notification APIs', async () => {
    const { container } = render(rootContainer(<div id="page-root" />));
    expect(container.querySelector('#page-root')).not.toBeNull();

    // AppApiRegistrar registers in an effect; after one tick getMessage/getNotification are available
    await waitFor(() => {
      expect(getMessage()).toBeTruthy();
      expect(getNotification()).toBeTruthy();
    });
    expect(typeof getMessage()!.error).toBe('function');
    expect(typeof getNotification()!.open).toBe('function');
  });
});
