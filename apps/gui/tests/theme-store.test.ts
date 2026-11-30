import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';

type ThemeModule = Awaited<typeof import('$lib/stores/theme')>;

const KEY = 'wingman.theme';

async function freshModule(): Promise<ThemeModule> {
	vi.resetModules();
	return import('$lib/stores/theme');
}

describe('theme store', () => {
	beforeEach(() => {
		localStorage.removeItem(KEY);
		document.documentElement.dataset.theme = '';
	});

	afterEach(() => {
		vi.restoreAllMocks();
		vi.unstubAllGlobals();
		localStorage.removeItem(KEY);
	});

	it('defaults to dark and applies it to documentElement on module load', async () => {
		const { theme } = await freshModule();
		expect(get(theme)).toBe('dark');
		expect(document.documentElement.dataset.theme).toBe('dark');
	});

	it('restores a stored valid theme on initialization', async () => {
		localStorage.setItem(KEY, 'light');
		const { theme } = await freshModule();
		expect(get(theme)).toBe('light');
		expect(document.documentElement.dataset.theme).toBe('light');
	});

	it('falls back to dark on an invalid stored value', async () => {
		localStorage.setItem(KEY, 'blue');
		const { theme } = await freshModule();
		expect(get(theme)).toBe('dark');
	});

	it('falls back to dark when a localStorage read throws', async () => {
		vi.spyOn(Storage.prototype, 'getItem').mockImplementation(() => {
			throw new Error('blocked');
		});
		const { theme } = await freshModule();
		expect(get(theme)).toBe('dark');
	});

	it('loads without failing when document is unavailable (SSR/restricted environment)', async () => {
		vi.stubGlobal('document', undefined);
		const { theme } = await freshModule();
		expect(get(theme)).toBe('dark');
	});

	it('applies setTheme to the dataset and persists it', async () => {
		const { setTheme } = await freshModule();
		setTheme('light');
		expect(document.documentElement.dataset.theme).toBe('light');
		expect(localStorage.getItem(KEY)).toBe('light');
	});

	it('silently ignores persistence failure in setTheme', async () => {
		const { setTheme } = await freshModule();
		vi.spyOn(Storage.prototype, 'setItem').mockImplementation(() => {
			throw new Error('quota');
		});
		expect(() => setTheme('light')).not.toThrow();
		expect(document.documentElement.dataset.theme).toBe('light');
	});

	it('toggles back and forth between dark and light', async () => {
		const { theme, toggleTheme } = await freshModule();
		toggleTheme();
		expect(get(theme)).toBe('light');
		toggleTheme();
		expect(get(theme)).toBe('dark');
		expect(localStorage.getItem(KEY)).toBe('dark');
	});

	it('bases toggleTheme on the stored value rather than the current store value (predictable after external changes)', async () => {
		localStorage.setItem(KEY, 'light');
		const { theme, toggleTheme } = await freshModule();
		expect(get(theme)).toBe('light');
		toggleTheme();
		expect(get(theme)).toBe('dark');
	});
});
