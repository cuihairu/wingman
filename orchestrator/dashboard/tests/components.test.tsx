/**
 * Basic components: PageStatePanel (all tones / badge / actions / extra),
 * HeaderDropdown, RightContent (SelectLang / Question),
 * AvatarDropdown (loading / normal / menu click logout and navigation),
 * ScreenshotView (empty frame / frame update throttling / switch / refresh).
 */
import { render, screen, fireEvent, act } from '@testing-library/react';
import React from 'react';

const mockUseModel = jest.fn();
const historyMock = { push: jest.fn(), replace: jest.fn() };
const mockCapturedMenuProps: Record<string, any> = {};

jest.mock('@umijs/max', () => ({
  __esModule: true,
  history: historyMock,
  useModel: (...args: unknown[]) => mockUseModel(...args),
  SelectLang: () => <div data-testid="select-lang" />,
}));

jest.mock('@/components/HeaderDropdown', () => ({
  __esModule: true,
  default: (props: any) => {
    mockCapturedMenuProps.menu = props.menu;
    return <div data-testid="hd-capture">{props.children}</div>;
  },
}));

import PageStatePanel from '@/components/PageStatePanel';
import HeaderDropdown from '@/components/HeaderDropdown';
import { Question, SelectLang } from '@/components/RightContent';
import { AvatarDropdown, AvatarName } from '@/components/RightContent/AvatarDropdown';
import ScreenshotView from '@/components/ScreenshotView';

describe('PageStatePanel', () => {
  it('defaults to info with no badge', () => {
    render(<PageStatePanel title="Title" description="Description" />);
    expect(screen.getByText('Title')).toBeInTheDocument();
    expect(screen.getByText('Description')).toBeInTheDocument();
  });

  it('renders all four tones', () => {
    const tones = ['info', 'success', 'warning', 'error'] as const;
    for (const tone of tones) {
      const { unmount } = render(<PageStatePanel title={`t-${tone}`} tone={tone} />);
      expect(screen.getByText(`t-${tone}`)).toBeInTheDocument();
      unmount();
    }
  });

  it('badgeText + actions + extra', () => {
    render(
      <PageStatePanel
        title="Badged"
        badgeText="404"
        actions={<button>Action</button>}
        extra={<div>Extra content</div>}
      />,
    );
    expect(screen.getByText('404')).toBeInTheDocument();
    expect(screen.getByText('Badged')).toBeInTheDocument();
    expect(screen.getByText('Action')).toBeInTheDocument();
    expect(screen.getByText('Extra content')).toBeInTheDocument();
  });
});

describe('RightContent', () => {
  it('renders SelectLang through the mock', () => {
    render(<SelectLang />);
    expect(screen.getByTestId('select-lang')).toBeInTheDocument();
  });

  it('opens the docs link on Question click', () => {
    const openSpy = jest.spyOn(window, 'open').mockImplementation(() => null);
    const { container } = render(<Question />);
    fireEvent.click(container.firstElementChild!);
    expect(openSpy).toHaveBeenCalledWith(
      'https://github.com/cuihairu/wingman/tree/main/docs/guide/dashboard.md',
    );
    openSpy.mockRestore();
  });
});

describe('AvatarDropdown', () => {
  beforeEach(() => {
    jest.clearAllMocks();
  });

  it('renders the current username in AvatarName', () => {
    mockUseModel.mockReturnValue({
      initialState: { currentUser: { name: 'admin' } },
      setInitialState: jest.fn(),
    });
    render(<AvatarName />);
    expect(screen.getByText('admin')).toBeInTheDocument();
  });

  it('renders an empty span when initialState is null', () => {
    mockUseModel.mockReturnValue({ initialState: null, setInitialState: jest.fn() });
    const { container } = render(<AvatarName />);
    expect(container.querySelector('span.anticon')).toBeInTheDocument();
  });

  it('localStorage errors during logout do not block navigation', async () => {
    mockUseModel.mockReturnValue({
      initialState: { currentUser: { name: 'op' } },
      setInitialState: jest.fn(),
    });
    const removeItem = window.localStorage.removeItem as jest.Mock;
    removeItem.mockImplementationOnce(() => {
      throw new Error('blocked');
    });
    render(<AvatarDropdown>op</AvatarDropdown>);

    await act(async () => {
      mockCapturedMenuProps.menu.onClick({ key: 'logout' });
    });

    expect(historyMock.replace).toHaveBeenCalled();
  });

  it('does not navigate again when already on the login page', async () => {
    mockUseModel.mockReturnValue({
      initialState: { currentUser: { name: 'op' } },
      setInitialState: jest.fn(),
    });
    window.history.replaceState({}, '', '/user/login');
    render(<AvatarDropdown>op</AvatarDropdown>);

    await act(async () => {
      mockCapturedMenuProps.menu.onClick({ key: 'logout' });
    });

    expect(historyMock.replace).not.toHaveBeenCalled();
    window.history.replaceState({}, '', '/');
  });

  it('logout does not append a redirect when the URL already has a redirect param', async () => {
    mockUseModel.mockReturnValue({
      initialState: { currentUser: { name: 'op' } },
      setInitialState: jest.fn(),
    });
    window.history.replaceState({}, '', '/?redirect=%2Fsomewhere');
    render(<AvatarDropdown>op</AvatarDropdown>);

    await act(async () => {
      mockCapturedMenuProps.menu.onClick({ key: 'logout' });
    });

    expect(historyMock.replace).not.toHaveBeenCalled();
    window.history.replaceState({}, '', '/');
  });

  it('renders a loading Spin when initialState is missing', () => {
    mockUseModel.mockReturnValue({ initialState: undefined, setInitialState: jest.fn() });
    const { container } = render(<AvatarDropdown />);
    expect(container.querySelector('.ant-spin')).toBeInTheDocument();
  });

  it('renders a loading Spin when currentUser is missing', () => {
    mockUseModel.mockReturnValue({ initialState: {}, setInitialState: jest.fn() });
    const { container } = render(<AvatarDropdown />);
    expect(container.querySelector('.ant-spin')).toBeInTheDocument();
  });

  it('renders HeaderDropdown in the normal state and passes the menu', () => {
    mockUseModel.mockReturnValue({
      initialState: { currentUser: { name: 'op' } },
      setInitialState: jest.fn(),
    });
    render(
      <AvatarDropdown menu>
        <span>op-avatar</span>
      </AvatarDropdown>,
    );
    expect(screen.getByTestId('hd-capture')).toBeInTheDocument();
    // menu=true includes account center + divider + logout
    const items = mockCapturedMenuProps.menu.items;
    expect(items.some((item: any) => item?.key === 'center')).toBe(true);
    expect(items.some((item: any) => item?.type === 'divider')).toBe(true);
    expect(items.some((item: any) => item?.key === 'logout')).toBe(true);
  });

  it('no account-center item when menu=false', () => {
    mockUseModel.mockReturnValue({
      initialState: { currentUser: { name: 'op' } },
      setInitialState: jest.fn(),
    });
    render(<AvatarDropdown>op</AvatarDropdown>);
    const items = mockCapturedMenuProps.menu.items;
    expect(items.some((item: any) => item?.key === 'center')).toBe(false);
    expect(items.some((item: any) => item?.key === 'logout')).toBe(true);
  });

  it('menu logout: flushSync clears the user and navigates to the login page (with redirect)', async () => {
    const setInitialState = jest.fn();
    mockUseModel.mockReturnValue({
      initialState: { currentUser: { name: 'op' } },
      setInitialState,
    });
    render(<AvatarDropdown>op</AvatarDropdown>);

    await act(async () => {
      mockCapturedMenuProps.menu.onClick({ key: 'logout' });
    });

    expect(setInitialState).toHaveBeenCalled();
    expect(historyMock.replace).toHaveBeenCalledWith({
      pathname: '/user/login',
      search: expect.stringContaining('redirect'),
    });
  });

  it('non-logout menu item navigates to the account page', async () => {
    mockUseModel.mockReturnValue({
      initialState: { currentUser: { name: 'op' } },
      setInitialState: jest.fn(),
    });
    render(<AvatarDropdown>op</AvatarDropdown>);

    await act(async () => {
      mockCapturedMenuProps.menu.onClick({ key: 'center' });
    });

    expect(historyMock.push).toHaveBeenCalledWith('/admin/account/center');
  });

  it('setInitialState updater runs on logout and clears currentUser', async () => {
    let applied: unknown;
    const setInitialState = jest.fn((updater: (s: unknown) => unknown) => {
      applied = updater?.({ currentUser: { name: 'op' } });
    });
    mockUseModel.mockReturnValue({
      initialState: { currentUser: { name: 'op' } },
      setInitialState,
    });
    render(<AvatarDropdown>op</AvatarDropdown>);

    await act(async () => {
      mockCapturedMenuProps.menu.onClick({ key: 'logout' });
    });

    expect(setInitialState).toHaveBeenCalledTimes(1);
    // updater keeps the remaining fields based on the old state and only clears currentUser
    expect(applied).toEqual({ currentUser: undefined });
    expect(historyMock.replace).toHaveBeenCalled();
  });
});

describe('ScreenshotView', () => {
  beforeEach(() => {
    jest.useFakeTimers();
  });

  afterEach(() => {
    jest.useRealTimers();
  });

  it('shows the disconnected hint on an empty frame when ws is closed, and the off text when the switch is off', () => {
    const { container } = render(<ScreenshotView height={300} />);

    expect(screen.getByText('无法接收游戏画面，请检查与 Agent 的连接后重试')).toBeInTheDocument(); // i18n-keep

    const switchEl = container.querySelector('.ant-switch')!;
    act(() => {
      fireEvent.click(switchEl);
    });
    expect(screen.getByText('预览已关闭')).toBeInTheDocument(); // i18n-keep
  });

  it('shows the waiting hint on an empty frame when ws is connected', async () => {
    const wsModule = await import('@/services/websocket');
    class FakeWS {
      static OPEN = 1;
      readyState = 0;
      onopen: (() => void) | null = null;
      onclose: (() => void) | null = null;
      close = jest.fn();
      simulateOpen() {
        this.readyState = FakeWS.OPEN;
        this.onopen?.();
      }
    }
    (global as any).WebSocket = FakeWS;
    wsModule.default.connect();
    const socket = (wsModule.default as unknown as { ws: FakeWS }).ws;
    socket!.simulateOpen();

    render(<ScreenshotView height={300} />);
    expect(screen.getByText('连接 Agent 后此处将实时显示游戏画面')).toBeInTheDocument(); // i18n-keep
    expect(
      screen.queryByText('无法接收游戏画面，请检查与 Agent 的连接后重试'), // i18n-keep
    ).not.toBeInTheDocument();

    wsModule.default.disconnect();
    (global as any).WebSocket = undefined;
  });

  it('refresh button triggers the loading state', () => {
    const { container } = render(<ScreenshotView />);
    const refreshBtn = container.querySelector('button.ant-btn')!;
    act(() => {
      fireEvent.click(refreshBtn);
    });
    expect(refreshBtn.className).toContain('ant-btn-loading');
  });

  it('throttles screenshot frame updates by 50ms after subscribing; img onLoad clears loading', async () => {
    const wsModule = await import('@/services/websocket');
    class FakeWS {
      static OPEN = 1;
      readyState = 0;
      onopen: (() => void) | null = null;
      onmessage: ((e: { data: string }) => void) | null = null;
      onclose: (() => void) | null = null;
      onerror: (() => void) | null = null;
      close = jest.fn();
      send = jest.fn();
      simulateOpen() {
        this.readyState = FakeWS.OPEN;
        this.onopen?.();
      }
      simulateMessage(payload: unknown) {
        this.onmessage?.({ data: JSON.stringify(payload) });
      }
    }
    (global as any).WebSocket = FakeWS;
    wsModule.default.connect();
    const socket = (wsModule.default as unknown as { ws: FakeWS }).ws;
    socket!.simulateOpen();

    const { container } = render(<ScreenshotView />);

    act(() => {
      socket!.simulateMessage({
        type: 'screenshot',
        data: {
          image: 'data:image/png;base64,x',
          width: 800,
          height: 600,
          timestamp: 1700000000000,
        },
      });
    });
    act(() => {
      jest.advanceTimersByTime(60);
    });

    const img = screen.getByAltText('Screenshot') as HTMLImageElement;
    expect(img.src).toContain('data:image/png');

    // refresh sets loading; img onLoad clears it
    const refreshBtn = container.querySelector('button.ant-btn')!;
    act(() => {
      fireEvent.click(refreshBtn);
    });
    expect(refreshBtn.className).toContain('ant-btn-loading');
    act(() => {
      fireEvent.load(img);
    });
    expect(refreshBtn.className).not.toContain('ant-btn-loading');

    (global as any).WebSocket = undefined;
  });

  it('keeps only the last frame of two consecutive frames within the 50ms throttle window (clears the pending update timer)', async () => {
    const wsModule = await import('@/services/websocket');
    class FakeWS {
      static OPEN = 1;
      readyState = 0;
      onopen: (() => void) | null = null;
      onmessage: ((e: { data: string }) => void) | null = null;
      onclose: (() => void) | null = null;
      onerror: (() => void) | null = null;
      close = jest.fn();
      send = jest.fn();
      simulateOpen() {
        this.readyState = FakeWS.OPEN;
        this.onopen?.();
      }
      simulateMessage(payload: unknown) {
        this.onmessage?.({ data: JSON.stringify(payload) });
      }
    }
    (global as any).WebSocket = FakeWS;
    wsModule.default.connect();
    const socket = (wsModule.default as unknown as { ws: FakeWS }).ws;
    socket!.simulateOpen();

    const { container } = render(<ScreenshotView />);

    // Send A then B within the same throttle window: when B arrives it should clear A's pending timer
    act(() => {
      socket!.simulateMessage({
        type: 'screenshot',
        data: { image: 'data:image/png;base64,frameA', width: 1, height: 1, timestamp: 1 },
      });
      socket!.simulateMessage({
        type: 'screenshot',
        data: { image: 'data:image/png;base64,frameB', width: 2, height: 2, timestamp: 2 },
      });
    });
    act(() => {
      jest.advanceTimersByTime(60);
    });

    const img = screen.getByAltText('Screenshot') as HTMLImageElement;
    expect(img.src).toContain('frameB');
    expect(img.src).not.toContain('frameA');

    // Refresh button resets to non-loading
    const refreshBtn = container.querySelector('button.ant-btn')!;
    expect(refreshBtn.className).not.toContain('ant-btn-loading');

    (global as any).WebSocket = undefined;
  });

  it('can be re-enabled after the switch is turned off (re-enable branch)', async () => {
    render(<ScreenshotView />);

    const switchEl = () => document.querySelector('.ant-switch')!;
    // Turn off: clear the image and show the off text
    act(() => {
      fireEvent.click(switchEl());
    });
    expect(screen.getByText('预览已关闭')).toBeInTheDocument(); // i18n-keep

    // Turn back on: resubscribe; the cached current frame reappears after the throttle delay
    act(() => {
      fireEvent.click(switchEl());
    });
    act(() => {
      jest.advanceTimersByTime(60);
    });
    expect(screen.getByAltText('Screenshot')).toBeInTheDocument();
    expect(screen.queryByText('预览已关闭')).not.toBeInTheDocument(); // i18n-keep
  });
});
