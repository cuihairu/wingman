import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import TopBar from '../src/lib/components/layout/TopBar.svelte';
import Sidebar from '../src/lib/components/layout/Sidebar.svelte';
import { router } from '$lib/router.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';

/** Layout group 2: TopBar emergency-stop/start-stop-profile failure paths and the connected retry guard, Sidebar macros icon branch */

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
	await connection.disconnect();
});

afterEach(() => {
	vi.restoreAllMocks();
});

describe('TopBar: action failure paths', () => {
	it('emergency stop / start profile / stop profile failures each log an error', async () => {
		await connection.connect();
		vi.spyOn(connection, 'stopAll').mockRejectedValue(new Error('stop dead'));
		vi.spyOn(connection, 'startActiveProfile').mockRejectedValue(new Error('start dead'));
		vi.spyOn(connection, 'stopActiveProfile').mockRejectedValue(new Error('halt dead'));
		render(TopBar);

		await fireEvent.click(screen.getByTitle('急停')); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'error' && e.message === '急停失败: Error: stop dead')).toBe(true); // i18n-keep
		});

		await fireEvent.click(screen.getByTitle('启动当前配置')); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'error' && e.message === '启动当前配置失败: Error: start dead')).toBe(true); // i18n-keep
		});

		await fireEvent.click(screen.getByTitle('停止当前配置')); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'error' && e.message === '停止当前配置失败: Error: halt dead')).toBe(true); // i18n-keep
		});
	});

	it('clicking the status badge while connected does not retry (canRetry guard)', async () => {
		await connection.connect();
		const retrySpy = vi.spyOn(connection, 'retryNow');
		render(TopBar);

		await fireEvent.click(screen.getByRole('button', { name: /已连接/ })); // i18n-keep
		expect(retrySpy).not.toHaveBeenCalled();
		expect(get(logs).some(e => e.message.includes('已重新连接'))).toBe(false); // i18n-keep
	});
});

describe('Sidebar: nav icon branches', () => {
	it('renders the macro icon when the macros page is active (last named branch before the icon fallback)', () => {
		router.navigate('macros');
		const { container } = render(Sidebar);
		const active = container.querySelector('.nav-item.active, [aria-current="page"]');
		expect(active).toBeTruthy();
		expect(active!.textContent).toContain('宏'); // i18n-keep
	});
});
