import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';

type SettingsStore = Awaited<typeof import('$lib/stores/settings')>['settings'];
type Settings = ReturnType<typeof get<SettingsStore>>;

const KEY = 'wingman-settings';

async function freshStore(): Promise<SettingsStore> {
	vi.resetModules();
	const mod = await import('$lib/stores/settings');
	return mod.settings;
}

describe('settings store', () => {
	beforeEach(() => {
		localStorage.removeItem(KEY);
	});

	afterEach(() => {
		vi.restoreAllMocks();
		localStorage.removeItem(KEY);
	});

	it('returns default settings when nothing is stored', async () => {
		const settings = await freshStore();
		expect(get(settings)).toMatchObject({
			ipcEndpoint: 'wingman',
			orchestratorUrl: 'http://localhost:9527',
			autoReconnect: true,
			autoStart: false,
			minimizeOnStart: false,
			logLevel: 'info',
			theme: 'dark',
		});
	});

	it('merges stored settings with defaults (missing fields in old configs are filled in)', async () => {
		localStorage.setItem(KEY, JSON.stringify({ logLevel: 'warn', autoStart: true }));
		const settings = await freshStore();
		expect(get(settings)).toMatchObject({ logLevel: 'warn', autoStart: true, ipcEndpoint: 'wingman' });
	});

	it('falls back to defaults when the stored content is invalid JSON', async () => {
		localStorage.setItem(KEY, '{not json');
		const settings = await freshStore();
		expect(get(settings).logLevel).toBe('info');
	});

	it('falls back to defaults when localStorage.getItem throws (restricted Tauri webview)', async () => {
		vi.spyOn(Storage.prototype, 'getItem').mockImplementation(() => {
			throw new Error('storage blocked');
		});
		const settings = await freshStore();
		expect(get(settings).logLevel).toBe('info');
	});

	it('updates fields and persists them to localStorage', async () => {
		const settings = await freshStore();
		settings.update({ logLevel: 'error', autoReconnect: false });
		const saved = JSON.parse(localStorage.getItem(KEY)!);
		expect(saved).toMatchObject({ logLevel: 'error', autoReconnect: false });
		expect(get(settings).logLevel).toBe('error');
	});

	it('keeps in-memory state intact when persistence fails (setItem throws)', async () => {
		const settings = await freshStore();
		vi.spyOn(Storage.prototype, 'setItem').mockImplementation(() => {
			throw new Error('quota exceeded');
		});
		expect(() => settings.update({ logLevel: 'warn' })).not.toThrow();
		expect(get(settings).logLevel).toBe('warn');
	});
});
