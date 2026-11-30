import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, fireEvent, waitFor, cleanup } from '@testing-library/svelte';
import App from '../src/App.svelte';
import ColorPicker from '$lib/components/ColorPicker.svelte';
import DashboardPage from '../src/routes/dashboard/+page.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';
import { profiles } from '$lib/stores/profiles';
import { installCanvasStub, installTolerantStyleAttrStub, uninstallTolerantStyleAttrStub } from './helpers/test-utils';

/** Miscellaneous group 5: App route switching, heartbeat disconnect alert (invoke mode with fake timers), dashboard status field fallback, ColorPicker invalid color. */

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	installTolerantStyleAttrStub();
	installCanvasStub();
	logs.clear();
	for (const p of get(profiles)) await profiles.remove(p.id);
	await connection.connect();
});

afterEach(() => {
	// Renders from the static RTL instance must be cleaned up explicitly: with auto-cleanup disabled,
	// leftover components react to store updates in later tests and throw unhandled errors
	cleanup();
	uninstallTolerantStyleAttrStub();
	vi.useRealTimers();
	vi.restoreAllMocks();
});

describe('App: route switching', () => {
	it('sidebar navigates to the triggers page and screen page', async () => {
		const { container } = render(App);
		expect(container.querySelector('.content-area')).toBeTruthy();
		await fireEvent.click(screen.getByRole('button', { name: /触发器/ })); // i18n-keep
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '添加触发器' })).toBeInTheDocument(); // i18n-keep
		});
		await fireEvent.click(screen.getByRole('button', { name: /屏幕预览|屏幕/ })); // i18n-keep
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '刷新截图' })).toBeInTheDocument(); // i18n-keep
		});
	});
});

describe('App: heartbeat disconnect alert (invoke mode)', () => {
	it('heartbeat refresh failure writes a connection-lost log', async () => {
		vi.resetModules();
		localStorage.removeItem('wingman-settings');
		localStorage.removeItem('wingman.theme');
		let statusCalls = 0;
		(window as any).__TAURI_INVOKE__ = vi.fn((cmd: string) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'get_system_status') {
				statusCalls += 1;
				if (statusCalls === 1) {
					return { server: 'wingman', version: '1.0', uptime: 0, running_scripts: 0, paused: false };
				}
				throw new Error('ipc lost');
			}
			// The previous test leaves hash at #screen: the reloaded App renders the screen page,
			// so screenshot/display commands must return valid shapes or reading region.x during render throws unhandled errors
			if (cmd === 'capture_screenshot') {
				return {
					image: 'data:image/png;base64,', width: 800, height: 600, timestamp: 0,
					region: { x: 0, y: 0, width: 800, height: 600 },
				};
			}
			if (cmd === 'list_monitors') return [];
			return {};
		});
		// Intercept setInterval: capture the App heartbeat (5000ms) callback; do not actually schedule other intervals
		let heartbeat: (() => Promise<void>) | null = null;
		const origInterval = window.setInterval.bind(window);
		const origClear = window.clearInterval.bind(window);
		(window as any).setInterval = vi.fn((cb: any, ms?: number) => {
			if (ms === 5000) {
				heartbeat = cb;
				return 9999;
			}
			return 7777;
		});
		(window as any).clearInterval = vi.fn();

		try {
			const appMod = await import('../src/App.svelte');
			const connMod = await import('$lib/stores/connection');
			const logsMod = await import('$lib/stores/logs');
			const testingLib = await import('@testing-library/svelte');
			testingLib.render(appMod.default as any);
			// App auto-connect consumes the first (successful) get_system_status call
			await testingLib.waitFor(() => {
				expect(get(connMod.connection).connected).toBe(true);
				expect(heartbeat).toBeTruthy();
			});
			await heartbeat!();
			const messages = get(logsMod.logs).map(e => e.message);
			expect(messages.some(m => m.includes('与本地 runtime 的连接中断'))).toBe(true); // i18n-keep
		} finally {
			(window as any).setInterval = origInterval;
			(window as any).clearInterval = origClear;
			// Unmount normally (destroy effects) — brute-force DOM clearing leaves effects that react
			// to store updates in later tests and throw errors (unhandled error noise)
			(await import('@testing-library/svelte')).cleanup();
		}
	});
});

describe('Dashboard: status field fallback', () => {
	it('falls back to defaults when refresh returns empty server/version', async () => {
		vi.spyOn(connection, 'refresh').mockResolvedValue({
			server: '',
			version: '',
			uptime: 0,
			running_scripts: 0,
			paused: false,
		} as any);
		render(DashboardPage);
		await waitFor(() => {
			// empty server string falls back to 'wingman'
			expect(screen.getByText('server wingman')).toBeInTheDocument();
		});
	});
});

describe('ColorPicker: invalid color', () => {
	it('falls back to black preview for an invalid color', async () => {
		const { container } = render(ColorPicker, { value: 'not-a-color' });
		const preview = container.querySelector('.color-preview') as HTMLElement;
		expect(preview.getAttribute('style')).toContain('rgb(0, 0, 0)');
		// input is marked invalid
		expect(container.querySelector('.color-input')?.className).toContain('invalid');
	});
});
