import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';

/**
 * Supplementary tests for the script-files store (core paths in
 * script-files-store.test.ts). The store captures __TAURI_INVOKE__ at
 * module evaluation; invoke cases resetModules first then load dynamically;
 * subscribe is the composite form, read with read().
 */

function read<T>(sub: (fn: (v: T) => void) => () => void): T {
	let value!: T;
	const unsub = sub(v => { value = v; });
	unsub();
	return value;
}

let storeMod: { scriptFiles: any };

async function fresh(handler?: (cmd: string, args?: Record<string, unknown>) => unknown) {
	vi.resetModules();
	if (handler) {
		(window as any).__TAURI_INVOKE__ = vi.fn(handler);
	} else {
		delete (window as any).__TAURI_INVOKE__;
	}
	storeMod = await import('$lib/stores/script-files');
	return storeMod.scriptFiles;
}

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
});

afterEach(() => {
	delete (window as any).__TAURI_INVOKE__;
});

describe('script-files store (invoke mode)', () => {
	it('load fetches the list and normalizes entry fields', async () => {
		const invoke = vi.fn((cmd: string) => {
			if (cmd === 'list_script_files') {
				return {
					entries: [
						{ path: 'scripts', name: 'scripts', is_dir: true, size: 0, modified: 123 },
						{ path: 'scripts/a.lua', name: 'a.lua', is_dir: false, size: 42, modified: 456 },
					],
					truncated: true,
				};
			}
			return null;
		});
		const store = await fresh(invoke);

		await store.load();

		expect(invoke).toHaveBeenCalledWith('list_script_files', { subDir: null });
		const entries = read(store.subscribe.entries);
		expect(entries).toHaveLength(2);
		expect(entries[0]).toMatchObject({ path: 'scripts', is_dir: true, size: 0 });
		expect(entries[1]).toMatchObject({ path: 'scripts/a.lua', size: 42, modified: 456 });
		expect(read(store.subscribe.truncated)).toBe(true);
		expect(read(store.subscribe.loading)).toBe(false);
	});

	it('load supports a subdirectory arg and resets loading when done', async () => {
		const invoke = vi.fn((cmd: string) => {
			if (cmd === 'list_script_files') return { entries: [], truncated: false };
			return null;
		});
		const store = await fresh(invoke);

		await store.load('scripts');

		expect(invoke).toHaveBeenCalledWith('list_script_files', { subDir: 'scripts' });
		expect(read(store.subscribe.loading)).toBe(false);
	});

	it('loadRoot reads the scripts root directory info', async () => {
		const store = await fresh((cmd: string) => {
			if (cmd === 'get_scripts_root') return { root: '/opt/wingman/scripts', source: 'env' };
			return null;
		});

		await store.loadRoot();

		expect(read(store.subscribe.root)).toEqual({ root: '/opt/wingman/scripts', source: 'env' });
	});

	it('setRoot calls the backend, clears the selection and refreshes the list', async () => {
		const invoke = vi.fn((cmd: string) => {
			if (cmd === 'set_scripts_root') return { root: '/new/root', source: 'setting' };
			if (cmd === 'list_script_files') return { entries: [], truncated: false };
			return null;
		});
		const store = await fresh(invoke);
		store.setSelected('old.lua');

		await store.setRoot('/new/root');

		expect(invoke).toHaveBeenCalledWith('set_scripts_root', { path: '/new/root' });
		expect(invoke).toHaveBeenCalledWith('list_script_files', { subDir: null });
		expect(read(store.subscribe.root)).toEqual({ root: '/new/root', source: 'setting' });
		expect(read(store.subscribe.selected)).toBeNull();
	});

	it('create goes through write_script_file with empty content and refreshes', async () => {
		const invoke = vi.fn((cmd: string) => {
			if (cmd === 'write_script_file') return { path: 'scripts/new.lua', name: 'new.lua', is_dir: false, size: 0, modified: 1 };
			if (cmd === 'list_script_files') {
				return { entries: [{ path: 'scripts/new.lua', name: 'new.lua', is_dir: false, size: 0, modified: 1 }], truncated: false };
			}
			return null;
		});
		const store = await fresh(invoke);

		await store.create('scripts/new.lua');

		expect(invoke).toHaveBeenCalledWith('write_script_file', { path: 'scripts/new.lua', content: '' });
		expect(read(store.subscribe.entries).map(e => e.path)).toContain('scripts/new.lua');
	});

	it('remove clears the selection after deletion', async () => {
		const invoke = vi.fn(() => null);
		const store = await fresh(invoke);
		store.setSelected('scripts/old.lua');

		await store.remove('scripts/old.lua');

		expect(invoke).toHaveBeenCalledWith('delete_script_file', { path: 'scripts/old.lua' });
		expect(read(store.subscribe.selected)).toBeNull();
	});

	it('read returns the backend content', async () => {
		const store = await fresh((cmd: string) => {
			if (cmd === 'read_script_file') return { path: 'scripts/a.lua', content: '-- hi', size: 5, modified: 7 };
			return null;
		});

		const content = await store.read('scripts/a.lua');
		expect(content).toMatchObject({ path: 'scripts/a.lua', content: '-- hi', size: 5 });
	});
});

describe('script-files store (dev mode, no Tauri)', () => {
	it('load/loadRoot fill demo data for page smoke tests', async () => {
		const store = await fresh();

		await store.loadRoot();
		await store.load();

		expect(read(store.subscribe.entries).length).toBeGreaterThan(0);
		expect(store.currentRoot()).not.toBe('');
	});

	it('removeDev removes an entry locally and clears the selection', async () => {
		const store = await fresh();
		await store.load();
		const before = read(store.subscribe.entries).length;
		store.setSelected('scripts/example.lua');

		await store.removeDev('scripts/example.lua');

		const after = read(store.subscribe.entries);
		expect(after).toHaveLength(before - 1);
		expect(after.some(e => e.path === 'scripts/example.lua')).toBe(false);
		expect(read(store.subscribe.selected)).toBeNull();
	});

	it('read returns a preview for an existing demo file, errors on missing files and dirs', async () => {
		const store = await fresh();
		await store.load();

		const preview = await store.read('scripts/example.lua');
		expect(preview.content).toContain('-- dev 预览: scripts/example.lua'); // i18n-keep: dev preview text produced by src/stores/script-files.ts

		await expect(store.read('scripts/missing.lua')).rejects.toThrow('文件不存在'); // i18n-keep: error thrown by src/stores/script-files.ts
		await expect(store.read('scripts')).rejects.toThrow('文件不存在'); // i18n-keep
	});

	it('set injects entries and normalizes fields', async () => {
		const store = await fresh();

		store.set([
			{ path: 'x.lua', name: 'x.lua', is_dir: false, size: 3, modified: 9 },
			{ path: 'y.lua', name: '', is_dir: undefined as any, size: '12' as any, modified: null as any },
		], true);

		const entries = read(store.subscribe.entries);
		expect(entries[0]).toEqual({ path: 'x.lua', name: 'x.lua', is_dir: false, size: 3, modified: 9 });
		// missing-field fallbacks: name uses path, is_dir false, numbers 0
		expect(entries[1]).toEqual({ path: 'y.lua', name: 'y.lua', is_dir: false, size: 12, modified: 0 });
		expect(read(store.subscribe.truncated)).toBe(true);
	});
});
