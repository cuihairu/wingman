import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import { get } from 'svelte/store';
import Sidebar from '../src/lib/components/layout/Sidebar.svelte';
import TopBar from '../src/lib/components/layout/TopBar.svelte';
import { router } from '$lib/router.svelte';
import { connection } from '$lib/stores/connection';
import { profiles } from '$lib/stores/profiles';
import { logs } from '$lib/stores/logs';
import { theme, toggleTheme } from '$lib/stores/theme';

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	delete (window as any).__TAURI_INTERNALS__;
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	logs.clear();
	router.navigate('dashboard');
	// reset dev connection state (connection is a module-level singleton)
	await connection.disconnect();
	// profiles exposes no set; clear the list by removing one by one
	for (const p of get(profiles)) {
		await profiles.remove(p.id);
	}
});

/// invoke-mode TopBar tests live in tests/topbar-invoke.test.ts
/// (they need a full module-registry reset, which conflicts with the Svelte runtime's single instance)

describe('Sidebar', () => {
	it('renders all nav items and the tray button', () => {
		render(Sidebar);
		for (const label of ['仪表板', '脚本管理', '屏幕预览', '日志', '触发器', '宏录制', '设置']) { // i18n-keep
			expect(screen.getByTitle(label)).toBeInTheDocument();
		}
		expect(screen.getByTitle('最小化到托盘')).toBeInTheDocument(); // i18n-keep
	});

	it('clicking a nav item updates the route and marks active/aria-current', async () => {
		render(Sidebar);
		const scriptsBtn = screen.getByTitle('脚本管理'); // i18n-keep
		expect(scriptsBtn).not.toHaveClass('active');
		expect(scriptsBtn).not.toHaveAttribute('aria-current');

		await fireEvent.click(scriptsBtn);
		expect(get(router.current)).toBe('scripts');
		expect(scriptsBtn).toHaveClass('active');
		expect(scriptsBtn).toHaveAttribute('aria-current', 'page');
		// other items are not active
		expect(screen.getByTitle('仪表板')).not.toHaveClass('active'); // i18n-keep
	});

	it('dev mode tray button click logs a hint', async () => {
		render(Sidebar);
		await fireEvent.click(screen.getByTitle('最小化到托盘')); // i18n-keep
		expect(get(logs).some(e => e.message === '开发模式下无法最小化到托盘')).toBe(true); // i18n-keep
	});

	it('invoke mode tray button click calls window hide', async () => {
		const internalsInvoke = vi.fn(async () => null);
		(window as any).__TAURI_INTERNALS__ = {
			metadata: { currentWindow: { label: 'main' } },
			invoke: internalsInvoke,
		};
		(window as any).__TAURI_INVOKE__ = vi.fn();
		render(Sidebar);
		await fireEvent.click(screen.getByTitle('最小化到托盘')); // i18n-keep
		await waitFor(() => {
			expect(internalsInvoke).toHaveBeenCalledWith('plugin:window|hide', { label: 'main' }, undefined);
		});
		expect(get(logs)).toHaveLength(0);
	});

	it('invoke mode hide failure logs an error', async () => {
		const internalsInvoke = vi.fn(async () => {
			throw new Error('boom');
		});
		(window as any).__TAURI_INTERNALS__ = {
			metadata: { currentWindow: { label: 'main' } },
			invoke: internalsInvoke,
		};
		(window as any).__TAURI_INVOKE__ = vi.fn();
		render(Sidebar);
		await fireEvent.click(screen.getByTitle('最小化到托盘')); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'error' && e.message.includes('最小化到托盘失败'))).toBe(true); // i18n-keep
		});
	});
});

describe('TopBar (dev mode)', () => {
	it('shows status and version when disconnected, no action buttons', () => {
		render(TopBar);
		expect(screen.getByText('未连接')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('-')).toBeInTheDocument(); // default version
		expect(screen.getByText('选择配置')).toBeInTheDocument(); // i18n-keep
		expect(screen.queryByTitle('急停')).not.toBeInTheDocument(); // i18n-keep
		expect(screen.queryByTitle('暂停全部')).not.toBeInTheDocument(); // i18n-keep
		// theme and refresh buttons are always present
		expect(screen.getByTitle('切换到亮色')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByTitle('刷新')).toBeInTheDocument(); // i18n-keep
	});

	it('action buttons appear after connect; pause toggles label and icon', async () => {
		await connection.connect();
		render(TopBar);
		expect(screen.getByText('已连接')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByTitle('急停')).toBeInTheDocument(); // i18n-keep

		expect(screen.getByTitle('暂停全部')).toBeInTheDocument(); // i18n-keep
		await fireEvent.click(screen.getByTitle('暂停全部')); // i18n-keep
		expect(get(connection).paused).toBe(true);
		expect(screen.getByTitle('恢复运行')).toBeInTheDocument(); // i18n-keep
	});

	it('emergency stop / start profile / stop profile write logs', async () => {
		await connection.connect();
		render(TopBar);
		await fireEvent.click(screen.getByTitle('急停')); // i18n-keep
		await fireEvent.click(screen.getByTitle('启动当前配置')); // i18n-keep
		await fireEvent.click(screen.getByTitle('停止当前配置')); // i18n-keep
		const messages = get(logs).map(e => e.message);
		expect(messages).toContain('已急停脚本: 0'); // i18n-keep
		expect(messages).toContain('已启动当前配置脚本: 0'); // i18n-keep
		expect(messages).toContain('已停止当前配置脚本: 0'); // i18n-keep
		const types = get(logs).map(e => e.type);
		expect(types).toEqual(['warning', 'success', 'info']);
	});

	it('refresh button calls refresh only when connected', async () => {
		render(TopBar);
		const refreshSpy = vi.spyOn(connection, 'refresh');
		await fireEvent.click(screen.getByTitle('刷新')); // i18n-keep
		expect(refreshSpy).not.toHaveBeenCalled();

		await connection.connect();
		await fireEvent.click(screen.getByTitle('刷新')); // i18n-keep
		expect(refreshSpy).toHaveBeenCalledTimes(1);
	});

	it('remote badge renders text per state', async () => {
		await connection.connect();
		const { container } = render(TopBar);

		connection.setRemoteState('connected', '');
		await waitFor(() => {
			expect(screen.getByText('远程在线')).toBeInTheDocument(); // i18n-keep
		});
		expect(container.querySelector('.remote-connected')).toBeInTheDocument();

		connection.setRemoteState('reconnecting', 'heartbeat lost');
		await waitFor(() => {
			expect(screen.getByText('远程重连')).toBeInTheDocument(); // i18n-keep
		});
		expect(container.querySelector('.remote-reconnecting')).toBeInTheDocument();

		connection.setRemoteState('error', 'boom');
		await waitFor(() => {
			expect(screen.getByText('远程异常')).toBeInTheDocument(); // i18n-keep
		});

		connection.setRemoteState('disconnected', '');
		await waitFor(() => {
			expect(screen.getByText('远程离线')).toBeInTheDocument(); // i18n-keep
		});
	});

	it('profile dropdown: empty list, selection and manage entry', async () => {
		profiles.loadDevData();
		render(TopBar);

		// initially shows the active profile name
		expect(screen.getByText('默认配置')).toBeInTheDocument(); // i18n-keep

		await fireEvent.click(screen.getByRole('button', { name: /默认配置/ })); // i18n-keep
		expect(screen.getByText('管理配置...')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('游戏配置 1')).toBeInTheDocument(); // i18n-keep

		await fireEvent.click(screen.getByText('游戏配置 1')); // i18n-keep
		expect(get(profiles.activeId)).toBe('game1');
		expect(screen.queryByText('管理配置...')).not.toBeInTheDocument(); // i18n-keep: collapsed after selection

		await fireEvent.click(screen.getByRole('button', { name: /游戏配置 1/ })); // i18n-keep
		await fireEvent.click(screen.getByText('管理配置...')); // i18n-keep
		expect(get(router.current)).toBe('settings');
	});

	it('empty profile list shows a placeholder', async () => {
		render(TopBar);
		await fireEvent.click(screen.getByRole('button', { name: /选择配置/ })); // i18n-keep
		expect(screen.getByText('暂无配置')).toBeInTheDocument(); // i18n-keep
	});

	it('theme toggle button flips the theme', async () => {
		render(TopBar);
		expect(get(theme)).toBe('dark');
		await fireEvent.click(screen.getByTitle('切换到亮色')); // i18n-keep
		expect(get(theme)).toBe('light');
		expect(screen.getByTitle('切换到暗色')).toBeInTheDocument(); // i18n-keep
		// call it once directly to cover toggleTheme
		toggleTheme();
		expect(get(theme)).toBe('dark');
	});
});
