import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';

async function fresh() {
	vi.resetModules();
	return import('$lib/router.svelte');
}

describe('hash router', () => {
	beforeEach(() => {
		window.location.hash = '';
	});

	afterEach(() => {
		vi.restoreAllMocks();
	});

	it('defaults to dashboard when there is no initial hash', async () => {
		const { router } = await fresh();
		expect(get(router.current)).toBe('dashboard');
		expect(get(router)).toEqual({ current: 'dashboard' });
	});

	it('navigate updates the hash and state', async () => {
		const { router } = await fresh();
		router.navigate('scripts');
		expect(window.location.hash).toBe('#scripts');
		expect(get(router.current)).toBe('scripts');
		expect(get(router)).toEqual({ current: 'scripts' });
	});

	it('listens for hashchange after init (browser back/forward)', async () => {
		const { router } = await fresh();
		router.init();
		window.location.hash = '#logs';
		await new Promise(resolve => setTimeout(resolve, 0));
		expect(get(router.current)).toBe('logs');
	});

	it('falls back to dashboard when the hash becomes empty (#)', async () => {
		const { router } = await fresh();
		router.navigate('settings');
		router.init();
		window.location.hash = '#';
		await new Promise(resolve => setTimeout(resolve, 0));
		expect(get(router.current)).toBe('dashboard');
	});
});
