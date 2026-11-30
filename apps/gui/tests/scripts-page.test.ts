import { describe, it, expect, beforeEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, within, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/scripts/+page.svelte';
import { scripts, type ScriptInfo } from '$lib/stores/scripts';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';

function makeScript(id: string, state: ScriptInfo['state'], extra: Partial<ScriptInfo> = {}): ScriptInfo {
	return {
		id,
		name: `${id}.lua`,
		path: `scripts/${id}.lua`,
		size: 1024,
		is_running: state === 'running',
		state,
		error: '',
		loaded_at: 0,
		...extra,
	};
}

/// Locate a script's list item container by name
function itemOf(name: string): HTMLElement {
	return screen.getByText(name).closest('.script-item') as HTMLElement;
}

const SEARCH_PLACEHOLDER = '搜索名称或路径'; // i18n-keep: rendered placeholder from src/routes/scripts/+page.svelte

describe('Scripts page smoke tests', () => {
	beforeEach(async () => {
		delete (window as any).__TAURI_INVOKE__;
		scripts.set([]);
		logs.clear();
		/// in dev mode connect simulates a connected state directly
		await connection.connect();
	});

	it('renders the page skeleton and empty state', () => {
		render(Page);
		expect(screen.getByText('脚本管理')).toBeInTheDocument(); // i18n-keep: rendered page title from src/routes/scripts/+page.svelte
		expect(screen.getByText('还没有加载脚本')).toBeInTheDocument(); // i18n-keep: rendered empty-state text from src/routes/scripts/+page.svelte
		expect(screen.getByText('runtime IPC 已连接')).toBeInTheDocument(); // i18n-keep: rendered status text from src/routes/scripts/+page.svelte
	});

	it('metric cards count the total scripts and each state', () => {
		scripts.set([
			makeScript('r1', 'running'),
			makeScript('r2', 'running'),
			makeScript('p', 'paused'),
			makeScript('e', 'error'),
		]);
		const { container } = render(Page);
		const values = [...container.querySelectorAll('.metric-card strong')].map(el => el.textContent);
		expect(values).toEqual(['4', '2', '1', '1']);
	});

	it('renders the operation matrix and status chips by state', () => {
		scripts.set([
			makeScript('run', 'running'),
			makeScript('hold', 'paused'),
			makeScript('fresh', 'loaded'),
			makeScript('bad', 'error'),
			makeScript('idle', 'stopped'),
			makeScript('myst', 'unknown'),
		]);
		render(Page);

		const cases: Array<[string, string[], string]> = [
			['run.lua', ['暂停', '停止', '重启'], '运行中'], // i18n-keep: op labels/status chips from src/routes/scripts/+page.svelte
			['hold.lua', ['恢复', '停止', '重启'], '已暂停'], // i18n-keep
			['fresh.lua', ['启动', '卸载'], '已加载'], // i18n-keep
			['bad.lua', ['重试', '卸载'], '错误'], // i18n-keep
			['idle.lua', ['启动', '重启', '卸载'], '已停止'], // i18n-keep
			['myst.lua', ['启动', '重启', '卸载'], '未知'], // i18n-keep
		];
		for (const [name, ops, chip] of cases) {
			const item = itemOf(name);
			expect(within(item).getByText(chip)).toBeInTheDocument();
			const labels = within(item).getAllByRole('button').map(b => b.textContent?.trim());
			expect(labels).toEqual(ops);
		}
	});

	it('an error script error message is visible', () => {
		scripts.set([makeScript('bad', 'error', { error: 'lua panic' })]);
		render(Page);
		expect(screen.getByText('lua panic')).toBeInTheDocument();
	});

	it('search filtering matches name and path, case-insensitive', async () => {
		scripts.set([
			makeScript('farm', 'running'),
			makeScript('city', 'stopped'),
			makeScript('ore', 'paused', { name: 'ore.lua', path: 'scripts/deep/MINE.lua' }),
		]);
		render(Page);

		const search = screen.getByPlaceholderText(SEARCH_PLACEHOLDER);
		await fireEvent.input(search, { target: { value: 'farm' } });
		await waitFor(() => {
			expect(screen.getByText('farm.lua')).toBeInTheDocument();
			expect(screen.queryByText('city.lua')).not.toBeInTheDocument();
		});

		// only the path contains mine (uppercase input matches lowercase)
		await fireEvent.input(search, { target: { value: 'MINE' } });
		await waitFor(() => {
			expect(screen.queryByText('farm.lua')).not.toBeInTheDocument();
			expect(screen.getByText('ore.lua')).toBeInTheDocument();
		});
	});

	it('status filtering, combined filtering, and clearing filters', async () => {
		scripts.set([
			makeScript('farm', 'running'),
			makeScript('city', 'stopped'),
		]);
		render(Page);

		await fireEvent.click(screen.getByRole('button', { name: '运行中' })); // i18n-keep: rendered filter chip from src/routes/scripts/+page.svelte
		await waitFor(() => {
			expect(screen.getByText('farm.lua')).toBeInTheDocument();
			expect(screen.queryByText('city.lua')).not.toBeInTheDocument();
		});

		// combined: status=running + search city → no matches
		await fireEvent.input(screen.getByPlaceholderText(SEARCH_PLACEHOLDER), { target: { value: 'city' } });
		await waitFor(() => {
			expect(screen.getByText('没有匹配脚本')).toBeInTheDocument(); // i18n-keep: rendered empty-state text from src/routes/scripts/+page.svelte
		});

		await fireEvent.click(screen.getByRole('button', { name: '清除筛选' })); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		await waitFor(() => {
			expect(screen.getByText('farm.lua')).toBeInTheDocument();
			expect(screen.getByText('city.lua')).toBeInTheDocument();
		});
	});

	it('bulk operation buttons enable/disable by count', () => {
		scripts.set([makeScript('p', 'paused')]);
		render(Page);
		expect(screen.getByRole('button', { name: /全部暂停/ })).toBeDisabled(); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		expect(screen.getByRole('button', { name: /全部恢复/ })).toBeEnabled(); // i18n-keep
		expect(screen.getByRole('button', { name: /全部停止/ })).toBeEnabled(); // i18n-keep
	});

	it('clicking pause updates store state and logs', async () => {
		scripts.set([makeScript('r', 'running')]);
		render(Page);

		await fireEvent.click(within(itemOf('r.lua')).getByRole('button', { name: '暂停' })); // i18n-keep
		await waitFor(() => {
			expect(within(itemOf('r.lua')).getByText('已暂停')).toBeInTheDocument(); // i18n-keep: rendered status chip from src/routes/scripts/+page.svelte
			expect(get(scripts)[0].state).toBe('paused');
		});
		const entries = get(logs);
		expect(entries.some(e => e.message.includes('已暂停脚本: r.lua') && e.type === 'success')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
	});

	it('clicking unload removes the script from the list and returns to the empty state', async () => {
		scripts.set([makeScript('fresh', 'loaded')]);
		render(Page);

		await fireEvent.click(within(itemOf('fresh.lua')).getByRole('button', { name: '卸载' })); // i18n-keep
		await waitFor(() => {
			expect(screen.queryByText('fresh.lua')).not.toBeInTheDocument();
			expect(screen.getByText('还没有加载脚本')).toBeInTheDocument(); // i18n-keep
		});
	});

	it('UI state updates immediately after a runtime applyState event', async () => {
		scripts.set([makeScript('r', 'running')]);
		render(Page);
		expect(within(itemOf('r.lua')).getByText('运行中')).toBeInTheDocument(); // i18n-keep

		scripts.applyState('r', 'paused');
		await waitFor(() => {
			expect(within(itemOf('r.lua')).getByText('已暂停')).toBeInTheDocument(); // i18n-keep
		});
	});

	it('all operation buttons are disabled while IPC is disconnected', async () => {
		await connection.disconnect();
		scripts.set([makeScript('r', 'running')]);
		render(Page);

		expect(screen.getByText('runtime IPC 未连接')).toBeInTheDocument(); // i18n-keep: rendered status text from src/routes/scripts/+page.svelte
		for (const btn of within(itemOf('r.lua')).getAllByRole('button')) {
			expect(btn).toBeDisabled();
		}
		expect(screen.getByRole('button', { name: /全部暂停/ })).toBeDisabled(); // i18n-keep
		expect(screen.getByRole('button', { name: '启动脚本' })).toBeDisabled(); // i18n-keep
	});
});
