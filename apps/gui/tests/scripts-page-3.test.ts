import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, within, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/scripts/+page.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';
import { scripts, type ScriptInfo } from '$lib/stores/scripts';
import { scriptFiles } from '$lib/stores/script-files';

/**
 * Scripts page, group 3: uptime seconds tier and zero value, list
 * start/unload operations, dir entry click guard. Uptime tiers, bulk
 * operations and file management are in scripts-page-2.test.ts.
 */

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

function itemOf(name: string): HTMLElement {
	return screen.getByText(name).closest('.script-item') as HTMLElement;
}

function logMessages(): string[] {
	return get(logs).map(e => e.message);
}

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	scripts.set([]);
	logs.clear();
	await scriptFiles.setRoot('');
	scriptFiles.set([]);
	await connection.connect();
});

afterEach(() => {
	vi.restoreAllMocks();
});

describe('Scripts page: uptime boundaries', () => {
	it('seconds tier shows Ns; loaded_at of 0 shows -', async () => {
		scripts.set([
			makeScript('secs', 'running', { loaded_at: Date.now() - 5_000 }),
			makeScript('zero', 'running', { loaded_at: 0 }),
		]);
		render(Page);

		const secsItem = itemOf('secs.lua');
		const zeroItem = itemOf('zero.lua');
		// within 5s (the page's nowTick advances each second, rounds to 4-5s at the boundary)
		expect(within(secsItem).getByText(/^⏱ /).textContent).toMatch(/^⏱ [1-9]s$/);
		// loaded_at=0 → scriptUptime falls back to '-'
		expect(within(zeroItem).getByText(/^⏱ /).textContent).toBe('⏱ -');
	});
});

describe('Scripts page: single-entry operations', () => {
	it('start operation on a stopped entry succeeds; unload operation works', async () => {
		scripts.set([makeScript('idle', 'stopped')]);
		render(Page);

		await fireEvent.click(within(itemOf('idle.lua')).getByRole('button', { name: '启动' })); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		await waitFor(() => {
			expect(logMessages().some(m => m === '已启动脚本: idle.lua')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});
		expect(get(scripts)[0].state).toBe('running');

		// a running entry can be stopped then unloaded
		await fireEvent.click(within(itemOf('idle.lua')).getByRole('button', { name: '停止' })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '已停止脚本: idle.lua')).toBe(true); // i18n-keep
		});
		await fireEvent.click(within(itemOf('idle.lua')).getByRole('button', { name: '卸载' })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '已卸载脚本: idle.lua')).toBe(true); // i18n-keep
		});
		expect(get(scripts)).toHaveLength(0);
	});
});

describe('Scripts page: file management guard', () => {
	it('clicking a directory entry does not enter preview', async () => {
		render(Page);
		scriptFiles.set([
			{ path: 'pack', name: 'pack', is_dir: true, size: 0, modified: Date.now() },
			{ path: 'pack/inner.lua', name: 'inner.lua', is_dir: false, size: 10, modified: Date.now() },
		]);
		await waitFor(() => {
			expect(screen.getByText('pack', { selector: '.file-name' })).toBeInTheDocument();
		});

		await fireEvent.click(screen.getByText('pack', { selector: '.file-name' }));
		await new Promise(r => setTimeout(r, 50));
		// the directory does not trigger a read: the preview stays in the empty state
		expect(screen.getByText('未选择文件')).toBeInTheDocument(); // i18n-keep: rendered empty-state text from src/routes/scripts/+page.svelte
	});
});
