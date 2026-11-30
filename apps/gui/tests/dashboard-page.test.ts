import { describe, it, expect, vi, beforeEach } from 'vitest';
import { render, screen, fireEvent, waitFor, within } from '@testing-library/svelte';
import { get } from 'svelte/store';
import Page from '../src/routes/dashboard/+page.svelte';
import { connection } from '$lib/stores/connection';
import { profiles, activeProfile } from '$lib/stores/profiles';
import { logs } from '$lib/stores/logs';
import { scripts, type ScriptInfo } from '$lib/stores/scripts';
import { triggers } from '$lib/stores/triggers';
import { router } from '$lib/router.svelte';

function makeScript(id: string, running: boolean, size = 1024): ScriptInfo {
	return { id, name: `${id}.lua`, path: `scripts/${id}.lua`, size, is_running: running, state: running ? 'running' : 'stopped', error: '', loaded_at: 0 };
}

const baseTrigger = { enabled: true, condition: { type: 'color_found', value: '', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 10, interval: 1000 }, actions: [] };

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
	router.navigate('dashboard');
	await connection.disconnect();
	scripts.set([]);
	triggers.set([]);
	for (const p of get(profiles)) {
		await profiles.remove(p.id);
	}
});

describe('Dashboard page', () => {
	it('disconnected: renders skeleton, quick actions disabled', () => {
		render(Page);
		expect(screen.getByText('仪表板')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('未连接')).toBeInTheDocument(); // i18n-keep: system status
		expect(screen.getByText('未选择配置')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByRole('button', { name: '启动当前配置' })).toBeDisabled(); // i18n-keep
		expect(screen.getByRole('button', { name: '停止当前配置' })).toBeDisabled(); // i18n-keep
		expect(screen.getByRole('button', { name: '暂停全部' })).toBeDisabled(); // i18n-keep
		expect(screen.getByRole('button', { name: '停止全部' })).toBeDisabled(); // i18n-keep
		expect(screen.getByText('暂无脚本')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('暂无触发器')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('暂无日志')).toBeInTheDocument(); // i18n-keep
	});

	it('clicking quick actions while disconnected logs errors (jsdom does not block disabled buttons)', async () => {
		render(Page);
		await fireEvent.click(screen.getByRole('button', { name: '启动当前配置' })); // i18n-keep
		await fireEvent.click(screen.getByRole('button', { name: '停止全部' })); // i18n-keep
		await fireEvent.click(screen.getByRole('button', { name: '暂停全部' })); // i18n-keep
		await fireEvent.click(screen.getByRole('button', { name: '停止当前配置' })); // i18n-keep
		const messages = get(logs).map(e => e.message);
		expect(messages.filter(m => m === '未连接到 runtime')).toHaveLength(4); // i18n-keep
	});

	it('uptime is formatted as HH:MM:SS', async () => {
		await connection.connect(); // dev refresh returns uptime 0 → 00:00:00
		render(Page);
		await waitFor(() => {
			expect(screen.getByText('00:00:00')).toBeInTheDocument();
		});
	});

	it('script list renders size format and running badge', async () => {
		await connection.connect();
		scripts.set([
			makeScript('tiny', false, 512),
			makeScript('kb', true, 2048),
			makeScript('mb', false, 3 * 1024 * 1024),
		]);
		render(Page);
		// size and path live in the same text node ({path} · {size}), so match the whole line
		expect(screen.getByText('scripts/tiny.lua · 512 B')).toBeInTheDocument();
		expect(screen.getByText('scripts/kb.lua · 2.0 KB')).toBeInTheDocument();
		expect(screen.getByText('scripts/mb.lua · 3.0 MB')).toBeInTheDocument();
		expect(screen.getByText('已停止 2')).toBeInTheDocument(); // i18n-keep
		// running-scripts metric prefers status.running_scripts (falls back to local count 1 when the dev snapshot is 0)
		expect(screen.getByText('1')).toBeInTheDocument();
		// the "running/stopped" wording overlaps the system status panel's statusLabel(); assertions scoped to the scripts panel
		const scriptsPanel = screen.getByText('脚本').closest('section') as HTMLElement; // i18n-keep
		expect(within(scriptsPanel).getAllByText('运行中')).toHaveLength(1); // i18n-keep
		expect(within(scriptsPanel).getAllByText('已停止')).toHaveLength(2); // i18n-keep
	});

	it('trigger list renders condition labels; unknown type normalizes to color_found', async () => {
		await connection.connect();
		triggers.set([
			{ id: '1', name: 'hp-bar', ...baseTrigger } as any,
			{ id: '2', name: 'timer', ...baseTrigger, condition: { ...baseTrigger.condition, type: 'time_elapsed' } } as any,
			{ id: '3', name: 'mystery', ...baseTrigger, enabled: false, condition: { ...baseTrigger.condition, type: 'mystery' } } as any,
		]);
		render(Page);
		// unknown types are normalized to color_found via normalizeConditionType (hp-bar + mystery, one row each)
		expect(screen.getAllByText('颜色找到 · 0 个动作')).toHaveLength(2); // i18n-keep
		expect(screen.getByText('定时触发 · 0 个动作')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('2/3')).toBeInTheDocument(); // enabled/total
		expect(screen.getByText('最近命中 0')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('停用')).toBeInTheDocument(); // i18n-keep
	});

	it('active profile shows name, stats and hotkey labels', async () => {
		await connection.connect();
		profiles.loadDevData(); // sample profiles carry no scripts/triggers; only the summary bindings are verified
		render(Page);
		expect(screen.getByText('默认配置')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('0 个脚本')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('0 个触发器')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('启动 F5')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('急停 F12')).toBeInTheDocument(); // i18n-keep
	});

	it('refresh button writes a log and updates the last refresh time', async () => {
		await connection.connect();
		render(Page);
		// mount triggers the first refresh; the in-flight button shows "refreshing", wait for it to settle
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '刷新' })).toBeInTheDocument(); // i18n-keep
		});
		await fireEvent.click(screen.getByRole('button', { name: '刷新' })); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.message === '仪表板已刷新')).toBe(true); // i18n-keep
		});
	});

	it('manage entry navigates to the settings page', async () => {
		render(Page);
		await fireEvent.click(screen.getByRole('button', { name: '管理' })); // i18n-keep
		expect(get(router.current)).toBe('settings');
	});

	it('connected without profile: start warns; with profile: four quick actions success path', async () => {
		await connection.connect();
		render(Page);

		// no active profile
		await fireEvent.click(screen.getByRole('button', { name: '启动当前配置' })); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'warning' && e.message === '未选择当前配置')).toBe(true); // i18n-keep
		});

		profiles.loadDevData();
		await fireEvent.click(screen.getByRole('button', { name: '启动当前配置' })); // i18n-keep
		await fireEvent.click(screen.getByRole('button', { name: '停止当前配置' })); // i18n-keep
		await fireEvent.click(screen.getByRole('button', { name: '停止全部' })); // i18n-keep
		await waitFor(() => {
			const messages = get(logs).map(e => e.message);
			expect(messages).toContain('已启动当前配置脚本: 0'); // i18n-keep
			expect(messages).toContain('已停止当前配置脚本: 0'); // i18n-keep
			expect(messages).toContain('已停止全部脚本: 0'); // i18n-keep
		});
	});

	it('pause all toggles state and logs', async () => {
		await connection.connect();
		render(Page);
		await fireEvent.click(screen.getByRole('button', { name: '暂停全部' })); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.message === '全部脚本已暂停')).toBe(true); // i18n-keep
		});
		expect(get(connection).paused).toBe(true);
		expect(screen.getByRole('button', { name: '恢复全部' })).toBeInTheDocument(); // i18n-keep
	});
});
