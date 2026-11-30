import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent, waitFor, within } from '@testing-library/svelte';
import { get } from 'svelte/store';
import App from '../src/App.svelte';
import { router } from '$lib/router.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';
import { scripts } from '$lib/stores/scripts';
import { triggers } from '$lib/stores/triggers';
import { profiles } from '$lib/stores/profiles';
import { screen as screenStore } from '$lib/stores/screen';
import {
	installCanvasStub,
	installPointerCaptureStub,
	installTolerantStyleAttrStub,
	uninstallTolerantStyleAttrStub,
} from './helpers/test-utils';

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	installPointerCaptureStub();
	installTolerantStyleAttrStub();
	installCanvasStub();
	logs.clear();
	await connection.disconnect();
	for (const s of get(scripts)) await scripts.stop(s.name);
	triggers.set([]);
	for (const p of get(profiles)) await profiles.remove(p.id);
	screenStore.clear();
	router.navigate('dashboard');
});

afterEach(() => {
	uninstallTolerantStyleAttrStub();
	screenStore.clear();
});

describe('App shell (dev mode)', () => {
	it('mount loads dev data and renders sidebar and dashboard', async () => {
		const { container } = render(App);
		expect(screen.getAllByText('Wingman').length).toBeGreaterThan(0); // Sidebar brand
		// page title duplicates sidebar nav text, so query within the content area
		const content = within(container.querySelector('.content-area')!);
		expect(content.getByText('系统状态')).toBeInTheDocument(); // i18n-keep: Dashboard section

		// dev data loaded
		await waitFor(() => {
			expect(get(profiles).some(p => p.id === 'game1')).toBe(true);
		});
		expect(get(logs).some(e => e.message === '开发模式已启动')).toBe(true); // i18n-keep
	});

	it('pause banner appears and can resume', async () => {
		const { container } = render(App);
		expect(container.querySelector('.pause-banner')).toBeNull();

		connection.togglePause();
		const banner = await waitFor(() => {
			const el = container.querySelector('.pause-banner')!;
			expect(el).not.toBeNull();
			return within(el);
		});
		expect(banner.getByText(/所有功能已暂停/)).toBeInTheDocument(); // i18n-keep
		// TopBar also has a "Resume" button; click within the banner only
		await fireEvent.click(banner.getByRole('button', { name: '恢复运行' })); // i18n-keep
		await waitFor(() => {
			expect(container.querySelector('.pause-banner')).toBeNull();
		});
	});

	it('route switch renders the corresponding page', async () => {
		const { container } = render(App);
		const content = () => within(container.querySelector('.content-area')!);

		router.navigate('logs');
		await waitFor(() => {
			expect(content().getByText('系统日志')).toBeInTheDocument(); // i18n-keep
		});

		router.navigate('settings');
		await waitFor(() => {
			expect(content().getByText('连接设置')).toBeInTheDocument(); // i18n-keep
		});

		router.navigate('triggers');
		await waitFor(() => {
			expect(content().getByText('管理和配置自动化触发器')).toBeInTheDocument(); // i18n-keep
		});

		router.navigate('macros');
		await waitFor(() => {
			// dev mount is connected, macros page usable
			expect(content().getByText('准备就绪')).toBeInTheDocument(); // i18n-keep
		});

		router.navigate('screen');
		await waitFor(() => {
			expect(content().getByText(/截图预览、拖拽框选区域/)).toBeInTheDocument(); // i18n-keep
		});

		router.navigate('scripts');
		await waitFor(() => {
			expect(content().getByText('脚本管理')).toBeInTheDocument(); // i18n-keep
		});

		router.navigate('dashboard');
		await waitFor(() => {
			expect(content().getByText('系统状态')).toBeInTheDocument(); // i18n-keep
		});

		// multiple cross-page switches: cover the branch dispatch paths after triggers in the else-if chain
		for (const [route, marker] of [
			['triggers', '管理和配置自动化触发器'], // i18n-keep
			['macros', '准备就绪'], // i18n-keep
			['updates', '检查 runtime 新版本，下载并校验升级制品'], // i18n-keep
			['triggers', '管理和配置自动化触发器'], // i18n-keep
			['dashboard', '系统状态'], // i18n-keep
		] as const) {
			router.navigate(route);
			await waitFor(() => {
				expect(content().getByText(marker)).toBeInTheDocument();
			});
		}
	});
});
