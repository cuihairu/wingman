import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/scripts/+page.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';
import { scripts, type ScriptInfo } from '$lib/stores/scripts';
import { scriptFiles, type ScriptFileEntry } from '$lib/stores/script-files';

/** Scripts page, group 5: uptime display, unnamed-script fallback, bulk stop with no target, dir entry interaction, running with nothing selected. */

function makeScript(extra: Partial<ScriptInfo> = {}): ScriptInfo {
	return {
		id: 's1',
		name: 'farm.lua',
		path: 'scripts/farm.lua',
		size: 1024,
		is_running: false,
		state: 'stopped',
		error: '',
		loaded_at: 0,
		...extra,
	} as ScriptInfo;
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

describe('Scripts page: uptime and unnamed fallback', () => {
	it('uptime is shown when loaded_at has a value', async () => {
		scripts.set([makeScript({ state: 'running', is_running: true, loaded_at: Date.now() - 5000 })]);
		render(Page);
		const uptime = document.querySelector('.uptime') as HTMLElement;
		await waitFor(() => {
			expect(uptime.textContent).toContain('⏱');
		});
		expect(uptime.textContent).not.toContain('-');
		expect(uptime.getAttribute('title')).toBe('自最近一次加载起的时长'); // i18n-keep: rendered title from src/routes/scripts/+page.svelte
	});

	it('when both name and path are empty, the badge and title fall back to id', async () => {
		scripts.set([makeScript({ id: 'ghost', name: '', path: '' })]);
		render(Page);
		// badge fileName(name||path) are both empty → empty string; title falls back to fileName('')
		expect(document.querySelector('.file-badge')?.textContent?.trim()).toBe('');
		expect(screen.getByText('ID ghost')).toBeInTheDocument();
	});
});

describe('Scripts page: bulk operations with no target', () => {
	it('stop-all with no running/paused scripts writes a warning log', async () => {
		scripts.set([makeScript({ state: 'stopped' })]);
		render(Page);
		const stopBtn = screen.getByRole('button', { name: /全部停止/ }); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		await fireEvent.click(stopBtn);
		await waitFor(() => {
			expect(get(logs).some(e => e.message === '没有符合条件的脚本' && e.type === 'warning')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});
	});
});

describe('Scripts page: directory entries', () => {
	it('directory entries show no size and clicking does not select', async () => {
		const dirEntry = { path: 'scripts', name: 'scripts', is_dir: true, size: 0, modified: Date.now() } as ScriptFileEntry;
		scriptFiles.set([dirEntry]);
		render(Page);
		await waitFor(() => {
			expect(screen.getByText('scripts')).toBeInTheDocument();
		});
		const row = screen.getByText('scripts').closest('button') as HTMLButtonElement;
		// directory entries' file-meta shows only modified time, not size
		expect(row.querySelector('.file-meta')?.textContent).not.toMatch(/\d+(\.\d+)?\s*(B|KB)/);
		// a click dispatched on a disabled button still reaches the handler: is_dir early-returns, no selection
		await fireEvent.click(row);
		await new Promise(r => setTimeout(r, 50));
		expect(row.getAttribute('aria-pressed')).toBeNull();
	});
});

describe('Scripts page: run with nothing selected', () => {
	it('with no file selected, the preview panel shows the empty state and no start button', async () => {
		scripts.set([]);
		render(Page);
		expect(screen.getByText('未选择文件')).toBeInTheDocument(); // i18n-keep: rendered empty-state text from src/routes/scripts/+page.svelte
		expect(document.querySelector('.preview-toolbar')).toBeNull();
	});
});
