import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/dashboard/+page.svelte';
import { router } from '$lib/router.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';
import { triggers } from '$lib/stores/triggers';
import { profiles, type GameProfile } from '$lib/stores/profiles';

/**
 * Dashboard group 2: quick action failure paths, refresh errors, the 3s auto refresh callback,
 * detail panel navigation entries and the conditionLabel unknown-type fallback.
 * See dashboard-page.test.ts for the skeleton/success paths.
 */

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
	triggers.set([]);
	await connection.disconnect();
});

afterEach(() => {
	vi.restoreAllMocks();
});

function logMessages(): string[] {
	return get(logs).map(e => e.message);
}

function fullProfile(id: string): GameProfile {
	return {
		id,
		name: `Profile-${id}`,
		version: '1.0',
		description: 'desc',
		window: { title: '', className: '', processName: '', exactMatch: false, fullscreen: false },
		colors: [], images: [], triggers: [],
		scripts: [{ name: 'main.lua', path: 'scripts/main.lua', autoStart: false, restartOnCrash: false, priority: 0 }],
		hotkeys: { start: ['F5'], stop: ['F6'], pause: ['F7'], emergencyStop: ['F12'] },
		settings: {},
	};
}

describe('Dashboard: quick action failure paths', () => {
	it('four quick action failures each log an error', async () => {
		await connection.connect();
		// the start action requires an active profile (otherwise it returns early with a warning)
		await profiles.importFromJson(JSON.stringify(fullProfile('p1')));
		await profiles.setActive('p1');
		vi.spyOn(connection, 'startActiveProfile').mockRejectedValue(new Error('start refused'));
		vi.spyOn(connection, 'stopActiveProfile').mockRejectedValue(new Error('stop refused'));
		vi.spyOn(connection, 'stopAll').mockRejectedValue(new Error('all refused'));
		vi.spyOn(connection, 'togglePause').mockRejectedValue(new Error('pause refused'));
		render(Page);

		await fireEvent.click(screen.getByRole('button', { name: /启动当前配置/ })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '启动当前配置失败: Error: start refused')).toBe(true); // i18n-keep
		});

		await fireEvent.click(screen.getByRole('button', { name: /停止当前配置/ })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '停止当前配置失败: Error: stop refused')).toBe(true); // i18n-keep
		});

		await fireEvent.click(screen.getByRole('button', { name: /停止全部/ })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '停止全部失败: Error: all refused')).toBe(true); // i18n-keep
		});

		await fireEvent.click(screen.getByRole('button', { name: /暂停全部|恢复全部/ })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '切换暂停状态失败: Error: pause refused')).toBe(true); // i18n-keep
		});
	});
});

describe('Dashboard: refresh errors and auto refresh', () => {
	it('refresh throwing logs an error (defensive branch)', async () => {
		await connection.connect();
		vi.spyOn(connection, 'refresh').mockRejectedValue(new Error('boom'));
		render(Page);

		await fireEvent.click(screen.getByRole('button', { name: /刷新/ })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '刷新仪表板失败: Error: boom')).toBe(true); // i18n-keep
		});
		// refreshing state is reset
		await waitFor(() => {
			expect(screen.getByRole('button', { name: /刷新/ })).not.toBeDisabled(); // i18n-keep
		});
	});

	it('3s auto refresh advances the last refresh time', async () => {
		await connection.connect();
		render(Page);
		// read the timestamp after the first refresh (mount effect) completes, then wait for the 3s interval callback to advance it again
		await waitFor(() => {
			expect(screen.getByText(/最近刷新/).textContent).not.toMatch(/最近刷新 -$/); // i18n-keep
		});
		const first = screen.getByText(/最近刷新/).textContent!; // i18n-keep
		await waitFor(() => {
			expect(screen.getByText(/最近刷新/).textContent).not.toBe(first); // i18n-keep
		}, { timeout: 4500 });
	});
});

describe('Dashboard: detail panel navigation and label fallback', () => {
	it('scripts/triggers/logs "Open" entries navigate', async () => {
		await connection.connect();
		render(Page);

		const panels = screen.getAllByRole('button', { name: '打开' }); // i18n-keep
		expect(panels).toHaveLength(3);

		await fireEvent.click(panels[0]);
		expect(get(router).current).toBe('scripts');
		await fireEvent.click(screen.getAllByRole('button', { name: '打开' })[1]); // i18n-keep
		expect(get(router).current).toBe('triggers');
		await fireEvent.click(screen.getAllByRole('button', { name: '打开' })[2]); // i18n-keep
		expect(get(router).current).toBe('logs');
	});

	it('conditionLabel shows unknown types verbatim (window_opened)', async () => {
		await connection.connect();
		triggers.set([{
			id: 'w1',
			name: 'window-watch',
			enabled: true,
			condition: { type: 'window_opened', value: 'x', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 0, interval: 0 } as any,
			actions: [],
		}]);
		render(Page);
		expect(screen.getByText('window-watch')).toBeInTheDocument();
		// window_opened is not in the labels table → raw type name shown
		expect(screen.getByText(/window_opened · 0 个动作/)).toBeInTheDocument(); // i18n-keep
	});
});
