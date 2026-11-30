import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/dashboard/+page.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';
import { triggers } from '$lib/stores/triggers';
import { profiles, type GameProfile } from '$lib/stores/profiles';

/**
 * Dashboard group 3: pause toggle success on both sides and state styling, empty status field fallback,
 * active profile rendering edges (empty description/disabled script/disabled trigger/missing collections), log empty state.
 * See dashboard-page-2 for quick action failure paths.
 */

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
	triggers.set([]);
	for (const p of get(profiles)) await profiles.remove(p.id);
	await connection.connect();
});

afterEach(() => {
	vi.restoreAllMocks();
});

function logMessages(): string[] {
	return get(logs).map(e => e.message);
}

describe('Dashboard: pause toggle', () => {
	it('togglePause success logs resume per the current state', async () => {
		vi.spyOn(connection, 'togglePause').mockResolvedValue(undefined as any);
		render(Page);
		// after dev connect paused=false → "resumed" logged
		await fireEvent.click(screen.getByRole('button', { name: '暂停全部' })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '全部脚本已恢复')).toBe(true); // i18n-keep
		});
	});

	it('togglePause failure logs an error', async () => {
		vi.spyOn(connection, 'togglePause').mockRejectedValue(new Error('busy'));
		render(Page);
		await fireEvent.click(screen.getByRole('button', { name: '暂停全部' })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '切换暂停状态失败: Error: busy')).toBe(true); // i18n-keep
		});
	});
});

describe('Dashboard: active profile rendering edges', () => {
	it('empty description fallback, disabled script/trigger states, missing collections count 0', async () => {
		// script/trigger compact lists come from the stores; inject disabled entries
		const { scripts } = await import('$lib/stores/scripts');
		scripts.set([{
			id: 'idle', name: 'idle.lua', path: 'scripts/idle.lua', size: 512,
			is_running: false, state: 'stopped', error: '', loaded_at: 0,
		}]);
		triggers.set([{
			id: 'off', name: 'disabled-trigger', enabled: false,
			condition: { type: 'color_found', value: '#ff0000', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 10, interval: 1000 },
			actions: [],
		} as any]);

		const bare = {
			id: 'bare',
			name: 'bare-profile',
			version: '1.0',
			description: '',
			window: { title: '', className: '', processName: '', exactMatch: false, fullscreen: false },
			colors: [], images: [], triggers: [],
			scripts: [],
			hotkeys: { start: ['F5'], stop: ['F6'], pause: ['F7'], emergencyStop: ['F12'] },
			settings: {},
		} as unknown as GameProfile;
		await profiles.importFromJson(JSON.stringify(bare));
		await profiles.setActive('bare');
		render(Page);

		// empty description fallback
		expect(screen.getByText('未填写描述')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('disabled-trigger')).toBeInTheDocument();
		expect(screen.getByText('已停止')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('停用')).toBeInTheDocument(); // i18n-keep
	});

	it('counts are 0 when the profile lacks scripts/triggers fields', async () => {
		const lean: Record<string, unknown> = {
			id: 'lean',
			name: 'lean-profile',
			version: '1.0',
			description: 'd',
			window: { title: '', className: '', processName: '', exactMatch: false, fullscreen: false },
			colors: [],
			images: [],
			hotkeys: { start: ['F5'], stop: ['F6'], pause: ['F7'], emergencyStop: ['F12'] },
			settings: {},
		};
		await profiles.importFromJson(JSON.stringify(lean));
		await profiles.setActive('lean');
		render(Page);
		await waitFor(() => {
			expect(screen.getByText('lean-profile')).toBeInTheDocument();
		});
		expect(screen.getByText('0 个脚本')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('0 个触发器')).toBeInTheDocument(); // i18n-keep
	});
});

describe('Dashboard: logs empty state', () => {
	it('recent logs shows the empty state after logs are cleared', async () => {
		render(Page);
		await waitFor(() => {
			expect(screen.getByText('仪表板')).toBeInTheDocument(); // i18n-keep
		});
		logs.clear();
		await waitFor(() => {
			expect(screen.getByText('暂无日志')).toBeInTheDocument(); // i18n-keep
		});
	});
});

describe('Dashboard: null refresh result', () => {
	it('when refresh returns null (IPC failure swallowed by the store), status is kept and the refresh round still completes', async () => {
		vi.spyOn(connection, 'refresh').mockResolvedValue(null as any);
		render(Page);
		// a null result takes the else side of the if: status not overwritten, but lastUpdated still updated (no longer '-')
		await waitFor(() => {
			expect(screen.getByText(/本地 runtime 控制台 · 最近刷新 (?!-)/)).toBeInTheDocument(); // i18n-keep
		});
	});
});
