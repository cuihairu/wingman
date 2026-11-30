import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { scriptFiles } from '$lib/stores/script-files';

/**
 * script-files store: dev (no invoke) and invoke modes.
 * The store captures __TAURI_INVOKE__ at module evaluation; invoke-mode cases
 * reset the module registry wholesale and load it dynamically.
 *
 * The store exposes subscribe as a set of subscription functions over
 * {entries,root,...}; use the read() helper to read a single value
 * (svelte's get() only accepts a full store object).
 */

/// Read the current value of a single subscription function
function read<T>(sub: (fn: (v: T) => void) => () => void): T {
	let value!: T;
	const unsub = sub(v => {
		value = v;
	});
	unsub();
	return value;
}

type ScriptFilesStore = Awaited<typeof import('$lib/stores/script-files')>['scriptFiles'];

const ENTRY = { path: 'a.lua', name: 'a.lua', is_dir: false, size: 10, modified: 111 };

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
	scriptFiles.set([]);
	scriptFiles.setSelected(null);
});

async function fresh(handler: (cmd: string, args?: Record<string, unknown>) => unknown) {
	vi.resetModules();
	(window as any).__TAURI_INVOKE__ = vi.fn(handler);
	const mod = await import('$lib/stores/script-files');
	return mod.scriptFiles as ScriptFilesStore;
}

afterEach(() => {
	delete (window as any).__TAURI_INVOKE__;
});

describe('script-files store (dev mode)', () => {
	it('set injects and normalizes missing fields, truncated optional', () => {
		scriptFiles.set([
			{ path: 'dir', name: '', is_dir: true, size: 0, modified: 5 },
			{ path: 'x/b.lua', name: '', is_dir: false, size: undefined as any, modified: NaN },
		], true);

		const items = read(scriptFiles.subscribe.entries);
		expect(items[0]).toEqual({ path: 'dir', name: 'dir', is_dir: true, size: 0, modified: 5 }); // name falls back to path
		expect(items[1].size).toBe(0);
		expect(Number.isNaN(items[1].modified)).toBe(false);
		expect(items[1].modified).toBe(0);
		expect(read(scriptFiles.subscribe.truncated)).toBe(true);

		scriptFiles.set([ENTRY]);
		expect(read(scriptFiles.subscribe.truncated)).toBe(false);
	});

	it('loadRoot/load inject demo data; setRoot with empty value restores default', async () => {
		expect(scriptFiles.currentRoot()).toBe('');
		await scriptFiles.loadRoot();
		expect(scriptFiles.currentRoot()).toBe('/dev/demo/scripts-root');

		await scriptFiles.load();
		expect(read(scriptFiles.subscribe.entries).map(e => e.path)).toEqual([
			'config', 'config/triggers.lua', 'scripts', 'scripts/example.lua', 'scripts/example.py',
		]);

		await scriptFiles.setRoot('D:/custom');
		expect(read(scriptFiles.subscribe.root)).toEqual({ root: 'D:/custom', source: 'setting' });

		await scriptFiles.setRoot('');
		expect(read(scriptFiles.subscribe.root)).toEqual({ root: '/dev/demo/scripts-root', source: 'default' });
	});

	it('read generates preview text on a hit; throws on a miss', async () => {
		scriptFiles.set([ENTRY]);
		const content = await scriptFiles.read('a.lua');
		expect(content).toEqual({ path: 'a.lua', content: '-- dev 预览: a.lua\na.lua (10 B)\n', size: 10, modified: 111 }); // i18n-keep: dev preview text produced by src/stores/script-files.ts

		await expect(scriptFiles.read('missing.lua')).rejects.toThrow('文件不存在'); // i18n-keep: error thrown by src/stores/script-files.ts
	});

	it('removeDev deletes locally and clears the selected entry', async () => {
		scriptFiles.set([ENTRY, { ...ENTRY, path: 'b.lua', name: 'b.lua' }]);
		scriptFiles.setSelected('a.lua');
		await scriptFiles.removeDev('a.lua');
		expect(read(scriptFiles.subscribe.entries).map(e => e.path)).toEqual(['b.lua']);
		expect(read(scriptFiles.subscribe.selected)).toBeNull();

		scriptFiles.setSelected('other');
		await scriptFiles.removeDev('b.lua');
		expect(read(scriptFiles.subscribe.selected)).toBe('other');
	});
});

describe('script-files store (invoke mode)', () => {
	it('loadRoot and setRoot go through IPC and trigger load', async () => {
		const calls: Array<[string, unknown]> = [];
		const store = await fresh((cmd, args) => {
			calls.push([cmd, args]);
			if (cmd === 'get_scripts_root') return { root: 'C:/scripts', source: 'env' };
			if (cmd === 'set_scripts_root') return { root: 'C:/scripts2', source: 'setting' };
			if (cmd === 'list_script_files') return { entries: [ENTRY], truncated: true };
			return null;
		});

		await store.loadRoot();
		expect(read(store.subscribe.root)).toEqual({ root: 'C:/scripts', source: 'env' });

		await store.setSelected('old.lua');
		await store.setRoot('C:/scripts2');
		expect(read(store.subscribe.root)).toEqual({ root: 'C:/scripts2', source: 'setting' });
		expect(read(store.subscribe.selected)).toBeNull(); // setRoot clears the selection
		expect(calls.some(([c]) => c === 'list_script_files')).toBe(true);
	});

	it('load normalizes the IPC result and maintains the loading state', async () => {
		const store = await fresh((cmd) => {
			if (cmd === 'list_script_files') {
				return { entries: [{ path: 'z.py', name: '', is_dir: 1, size: '9', modified: '7' }], truncated: 1 };
			}
			return null;
		});

		const loadingSamples: boolean[] = [];
		const unsub = store.subscribe.loading(v => loadingSamples.push(v));
		await store.load('sub');
		unsub();

		expect(loadingSamples[0]).toBe(false);
		expect(loadingSamples[loadingSamples.length - 1]).toBe(false);
		expect(loadingSamples.includes(true)).toBe(true);
		expect(read(store.subscribe.entries)[0]).toEqual({ path: 'z.py', name: 'z.py', is_dir: true, size: 9, modified: 7 });
		expect(read(store.subscribe.truncated)).toBe(true);
	});

	it('read/create/write/remove go through IPC; delete clears the selection and refreshes the list', async () => {
		const store = await fresh((cmd, args) => {
			if (cmd === 'read_script_file') return { path: args?.path, content: 'x', size: 1, modified: 2 };
			if (cmd === 'delete_script_file') return null;
			return null;
		});

		await expect(store.read('f.lua')).resolves.toEqual({ path: 'f.lua', content: 'x', size: 1, modified: 2 });

		await store.create('new.lua');
		await store.write('new.lua', 'code');
		expect((window as any).__TAURI_INVOKE__).toHaveBeenCalledWith('write_script_file', { path: 'new.lua', content: '' });
		expect((window as any).__TAURI_INVOKE__).toHaveBeenCalledWith('write_script_file', { path: 'new.lua', content: 'code' });

		store.setSelected('new.lua');
		await store.remove('new.lua');
		expect((window as any).__TAURI_INVOKE__).toHaveBeenCalledWith('delete_script_file', { path: 'new.lua' });
		expect(read(store.subscribe.selected)).toBeNull();

		// deleting a non-selected entry does not affect the selection
		store.setSelected('keep.lua');
		await store.remove('other.lua');
		expect(read(store.subscribe.selected)).toBe('keep.lua');

		// removeDev delegates to remove in invoke mode
		await store.removeDev('g.lua');
		expect((window as any).__TAURI_INVOKE__).toHaveBeenCalledWith('delete_script_file', { path: 'g.lua' });
	});

	it('loadRoot silently ignores IPC failure', async () => {
		const store = await fresh((cmd) => {
			if (cmd === 'get_scripts_root') throw new Error('boom');
			return null;
		});
		await expect(store.loadRoot()).resolves.toBeUndefined();
		expect(store.currentRoot()).toBe('');
	});
});
