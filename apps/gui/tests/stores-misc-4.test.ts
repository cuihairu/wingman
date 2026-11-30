import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';

/**
 * Store branch group 4: trigger serialization/markFired fallbacks, connection endpoint constant fallback,
 * screen default error text when throwing undefined, script-files empty entries and trailing-slash naming,
 * scripts entries missing an id, and profiles import overwrite with two entries.
 */

async function freshInvoke(handler: (cmd: string, args?: Record<string, unknown>) => unknown) {
	vi.resetModules();
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	(window as any).__TAURI_INVOKE__ = vi.fn(handler);
	return {
		triggers: await import('$lib/stores/triggers'),
		connection: await import('$lib/stores/connection'),
		settings: await import('$lib/stores/settings'),
		screen: await import('$lib/stores/screen'),
		scriptFiles: await import('$lib/stores/script-files'),
		scripts: await import('$lib/stores/scripts'),
		profiles: await import('$lib/stores/profiles'),
	};
}

function entriesOf(scriptFiles: any): Array<{ path: string; name: string }> {
	const snap: Array<{ path: string; name: string }> = [];
	(scriptFiles.scriptFiles.subscribe as any).entries((list: Array<{ path: string; name: string }>) => {
		snap.length = 0;
		snap.push(...list);
	})();
	return snap;
}

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
});

afterEach(() => {
	vi.restoreAllMocks();
	delete (window as any).__TAURI_INVOKE__;
});

describe('triggers store: branch fallbacks', () => {
	it('expands an empty object in serializeForRuntime for pixel_changed without a region', async () => {
		const { triggers } = await freshInvoke(() => ({}));
		const out = triggers.serializeForRuntime({
			id: 'p1',
			name: 'p',
			enabled: true,
			condition: { type: 'pixel_changed', value: '5,6' } as any,
			actions: [],
		});
		expect(out.condition.region).toMatchObject({ x: 5, y: 6 });
	});

	it('defaults y to 0 in normalizeTrigger when a region has x but no y', async () => {
		const { triggers } = await freshInvoke((cmd) => {
			if (cmd === 'get_triggers') {
				return [{ id: 'r1', name: 'r', enabled: true, trigger_type: 'pixel_changed', condition: { value: 'ignored', region: { x: 5 } } }];
			}
			return {};
		});
		const store = triggers.triggers;
		await store.load();
		expect(get(store)[0].condition.value).toBe('5,0');
	});

	it('yields an empty list when get_triggers returns null', async () => {
		const { triggers } = await freshInvoke((cmd) => {
			if (cmd === 'get_triggers') return null;
			return {};
		});
		const store = triggers.triggers;
		await store.load();
		expect(get(store)).toHaveLength(0);
	});

	it('misses everything in markFired when a missing id matches the empty string', async () => {
		const { triggers } = await freshInvoke(() => ({}));
		const store = triggers.triggers;
		await store.set([{ id: 't1', name: 'Heal', enabled: true, condition: { type: 'color_found', value: '#ff0000' } as any, actions: [] } as any]);
		store.markFired(undefined as any, 'NonexistentName');
		expect(get(store)[0].last_triggered).toBeFalsy();
	});
});

describe('connection store: endpoint constant fallback', () => {
	it('uses the default wingman endpoint when settings.ipcEndpoint is an empty string', async () => {
		const endpoints: unknown[] = [];
		const { connection, settings } = await freshInvoke((cmd, args) => {
			if (cmd === 'connect_ipc') {
				endpoints.push(args?.endpoint);
				return {};
			}
			if (cmd === 'get_system_status') return { server: 'wingman', version: '1.0', uptime: 0, running_scripts: 0, paused: false };
			if (cmd === 'get_ipc_state') return { connected: false, endpoint: '' };
			return {};
		});
		settings.settings.update({ ipcEndpoint: '' });
		await connection.connection.connect();
		expect(endpoints).toContain('wingman');
	});
});

describe('screen store: default text when undefined is thrown', () => {
	it('uses the default error text when capture throws undefined', async () => {
		const { screen } = await freshInvoke((cmd) => {
			if (cmd === 'capture_screenshot') return Promise.reject(undefined);
			if (cmd === 'list_monitors') return [];
			return {};
		});
		await screen.screen.capture().catch(() => {});
		expect(get(screen.screen).error).toBe('截图失败'); // i18n-keep
	});

	it('uses the default error text when listMonitors throws undefined', async () => {
		const { screen } = await freshInvoke((cmd) => {
			if (cmd === 'capture_screenshot') return { image: '', width: 1, height: 1, region: { x: 0, y: 0, width: 1, height: 1 }, timestamp: 0 };
			if (cmd === 'list_monitors') return Promise.reject(undefined);
			return {};
		});
		await screen.screen.listMonitors().catch(() => {});
		expect(get(screen.screen).monitorsError).toBe('无法枚举显示器'); // i18n-keep
	});
});

describe('script-files store: empty entries and trailing slash', () => {
	it('falls back to empty strings for null/empty-object list_script_files entries', async () => {
		const { scriptFiles } = await freshInvoke((cmd) => {
			if (cmd === 'list_script_files') return { entries: [null, {}] };
			return {};
		});
		await scriptFiles.scriptFiles.load();
		const list = entriesOf(scriptFiles);
		expect(list).toHaveLength(2);
		expect(list.every(e => e.path === '' && e.name === '')).toBe(true);
	});

	it('uses the whole path as the entry name when dev creates the root path "/"', async () => {
		vi.resetModules();
		delete (window as any).__TAURI_INVOKE__;
		const scriptFiles = await import('$lib/stores/script-files');
		await scriptFiles.scriptFiles.create('/');
		const list = entriesOf(scriptFiles);
		expect(list.some(e => e.path === '/' && e.name === '/')).toBe(true);
	});
});

describe('scripts store: entry missing an id', () => {
	it('falls back to an empty string when a get_scripts entry has no id', async () => {
		const { scripts } = await freshInvoke((cmd) => {
			if (cmd === 'get_scripts') return [{ name: 'anon.lua', path: 'anon.lua', state: 'idle' }];
			return {};
		});
		await scripts.scripts.load();
		expect(get(scripts.scripts)[0].id).toBe('');
	});
});

describe('profiles store: two-entry import overwrite', () => {
	it('leaves other entries untouched when importing an existing profile', async () => {
		// only the dev (no invoke) branch of importFromJson writes directly to the store
		vi.resetModules();
		delete (window as any).__TAURI_INVOKE__;
		const { profiles } = await import('$lib/stores/profiles');
		const mk = (id: string, name: string) => JSON.stringify({
			id, name, description: '', version: '1.0',
			window: { title: '', className: '', processName: '', exactMatch: false, fullscreen: false },
			colors: [], images: [], triggers: [], scripts: [],
			hotkeys: { start: ['F5'], stop: ['F6'], pause: ['F7'], emergencyStop: ['F12'] },
			settings: {},
		});
		const store = profiles;
		await store.importFromJson(mk('a', 'Alpha'));
		await store.importFromJson(mk('b', 'Beta'));
		await store.importFromJson(mk('a', 'AlphaUpdated'));
		const list = get(store);
		expect(list.map(p => p.id)).toEqual(['a', 'b']);
		expect(list.find(p => p.id === 'a')?.name).toBe('AlphaUpdated');
		expect(list.find(p => p.id === 'b')?.name).toBe('Beta');
	});
});
