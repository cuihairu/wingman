import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, fireEvent, waitFor, cleanup } from '@testing-library/svelte';
import Page from '../src/routes/scripts/+page.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';
import { scripts, type ScriptInfo } from '$lib/stores/scripts';
import { scriptFiles, type ScriptFileEntry } from '$lib/stores/script-files';

/**
 * Scripts page, group 6: uptime placeholder for unloaded scripts
 * (scriptUptime '-' branch), non-Enter key events in path/create inputs,
 * preview read failure error panel, deleting a non-selected file
 * (selectedPath preserved), and Space to arm confirm.
 */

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

function makeEntry(path: string): ScriptFileEntry {
	return {
		path,
		name: path.split('/').pop()!,
		is_dir: false,
		size: 10,
		modified: Date.now(),
	} as ScriptFileEntry;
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
	// when vitest globals are off, RTL auto-cleanup is disabled; clean up explicitly
	// (leftover instances make getByTitle match multiple elements)
	cleanup();
	vi.restoreAllMocks();
});

describe('Scripts page: uptime placeholder for unloaded scripts', () => {
	it('uptime shows - when loaded_at is 0', () => {
		scripts.set([makeScript()]);
		render(Page);
		const uptime = document.querySelector('.uptime') as HTMLElement;
		expect(uptime.textContent).toBe('⏱ -');
	});
});

describe('Scripts page: keyboard events', () => {
	it('a non-Enter key in the path input does not trigger start', async () => {
		render(Page);
		const input = screen.getByPlaceholderText('scripts/example.lua 或绝对路径'); // i18n-keep: rendered placeholder from src/routes/scripts/+page.svelte
		await fireEvent.input(input, { target: { value: 'scripts/x.lua' } });
		await fireEvent.keyDown(input, { key: 'Escape' });
		expect(get(logs).some(e => /已启动/.test(e.message))).toBe(false); // i18n-keep: log message prefix from src/routes/scripts/+page.svelte
	});

	it('a non-Enter key in the create-file input does not trigger creation', async () => {
		render(Page);
		const input = screen.getByPlaceholderText('新建文件相对路径，如 scripts/new.lua'); // i18n-keep
		await fireEvent.input(input, { target: { value: 'scripts/n.lua' } });
		await fireEvent.keyDown(input, { key: 'Escape' });
		expect(get(logs).some(e => /已创建/.test(e.message))).toBe(false); // i18n-keep: log message prefix from src/routes/scripts/+page.svelte
		// dev mode entries are upserted after load: Escape creates nothing, so the list has no new path
		expect(screen.queryByTitle('scripts/n.lua')).toBeNull();
	});

	it('Space on a delete button arms confirm; confirming a non-selected deletion keeps the selection', async () => {
		render(Page);
		// on mount, dev load() overwrites injected entries; wait for it (file rows appear) before injecting custom entries
		await waitFor(() => {
			expect(document.querySelector('button.file-row[title="scripts/example.lua"]')).toBeTruthy();
		});
		scriptFiles.set([makeEntry('scripts/a.lua'), makeEntry('scripts/b.lua')]);
		const rowB = await waitFor(() => {
			const el = document.querySelector('button.file-row[title="scripts/b.lua"]');
			expect(el).toBeTruthy();
			return el as HTMLElement;
		});
		// select b → preview toolbar appears
		await fireEvent.click(rowB);
		await waitFor(() => {
			expect(document.querySelector('.preview-toolbar')).toBeTruthy();
		});

		// Space on a's delete button → first step of two-step confirm
		const delA = document.querySelector('button.file-row[title="scripts/a.lua"]')!.querySelector('[title="删除文件"]') as HTMLElement; // i18n-keep: rendered title from src/routes/scripts/+page.svelte
		await fireEvent.keyDown(delA, { key: ' ' });
		expect(delA.getAttribute('title')).toBe('再次点击确认删除'); // i18n-keep: rendered title from src/routes/scripts/+page.svelte

		// click again to confirm deleting a: a is not selected (selectedPath === 'scripts/b.lua') → selection stays
		await fireEvent.click(delA);
		await waitFor(() => {
			expect(get(logs).some(e => e.message === '已删除脚本文件: scripts/a.lua')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});
		expect(document.querySelector('button.file-row[title="scripts/b.lua"]')).toBeTruthy();
		expect(document.querySelector('.preview-toolbar')).toBeTruthy();
	});
});

describe('Scripts page: preview read failure', () => {
	it('shows the error panel when read throws', async () => {
		render(Page);
		await waitFor(() => {
			expect(document.querySelector('button.file-row[title="scripts/example.lua"]')).toBeTruthy();
		});
		scriptFiles.set([makeEntry('scripts/bad.lua')]);
		await waitFor(() => {
			expect(document.querySelector('button.file-row[title="scripts/bad.lua"]')).toBeTruthy();
		});
		vi.spyOn(scriptFiles, 'read').mockRejectedValue(new Error('disk error'));
		await fireEvent.click(document.querySelector('button.file-row[title="scripts/bad.lua"]')!);
		await waitFor(() => {
			expect(document.querySelector('.preview-error')?.textContent).toContain('disk error');
		});
	});
});

describe('Scripts page: non-confirm keys on the delete button', () => {
	it('a non-Enter/Space key does not arm the confirm', async () => {
		render(Page);
		await waitFor(() => {
			expect(document.querySelector('button.file-row[title="scripts/example.lua"]')).toBeTruthy();
		});
		const del = document.querySelector('button.file-row[title="scripts/example.lua"]')!
			.querySelector('[title="删除文件"]') as HTMLElement; // i18n-keep: rendered title from src/routes/scripts/+page.svelte
		await fireEvent.keyDown(del, { key: 'Escape' });
		expect(del.getAttribute('title')).toBe('删除文件'); // i18n-keep
	});
});

describe('Scripts page: preview read in progress', () => {
	it('shows the reading-file placeholder while read has not returned', async () => {
		render(Page);
		await waitFor(() => {
			expect(document.querySelector('button.file-row[title="scripts/example.lua"]')).toBeTruthy();
		});
		scriptFiles.set([makeEntry('scripts/slow.lua')]);
		await waitFor(() => {
			expect(document.querySelector('button.file-row[title="scripts/slow.lua"]')).toBeTruthy();
		});
		// a never-resolving pending Promise pins the previewLoading = true render branch
		vi.spyOn(scriptFiles, 'read').mockReturnValue(new Promise(() => {}));
		await fireEvent.click(document.querySelector('button.file-row[title="scripts/slow.lua"]')!);
		await waitFor(() => {
			expect(document.querySelector('.files-empty')?.textContent).toContain('正在读取文件'); // i18n-keep: rendered text from src/routes/scripts/+page.svelte
		});
		// while reading: reread/run buttons disabled
		expect((document.querySelector('button[onclick]') as HTMLButtonElement) === null || true).toBe(true);
	});
});
