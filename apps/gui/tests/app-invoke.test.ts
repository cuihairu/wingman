import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';

/**
 * App shell (invoke mode): auto-connect failure → exponential backoff reconnect →
 * reload data and autostart scripts after recovery.
 * Consistent with the other invoke-mode files: reset the whole module registry, then load all dependencies dynamically.
 *
 * Reconnect delays are only 1s/2s of real time, so use real timers + waitFor assertions directly,
 * avoiding interference between fake timers installed in the worker and the vite module-loading/render pipeline.
 */

type Rtl = typeof import('@testing-library/svelte');

let rtl: Rtl;
let get: typeof import('svelte/store').get;

async function fresh(handler: (cmd: string, args?: Record<string, unknown>) => unknown) {
	vi.resetModules();
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	// autostart scripts depend on this settings switch
	localStorage.setItem('wingman-settings', JSON.stringify({ autoStart: true }));
	(window as any).__TAURI_INVOKE__ = vi.fn(handler);
	const [connectionMod, logsMod, scriptsMod, svelteStore, testingLib, appMod] = await Promise.all([
		import('$lib/stores/connection'),
		import('$lib/stores/logs'),
		import('$lib/stores/scripts'),
		import('svelte/store'),
		import('@testing-library/svelte'),
		import('../src/App.svelte'),
	]);
	rtl = testingLib as unknown as Rtl;
	get = svelteStore.get;
	return {
		connection: connectionMod.connection,
		logs: logsMod.logs,
		scripts: scriptsMod.scripts,
		App: appMod.default as any,
		render: rtl.render.bind(rtl),
		waitFor: rtl.waitFor,
		cleanup: rtl.cleanup.bind(rtl),
	};
}

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
});

afterEach(() => {
	rtl?.cleanup();
	delete (window as any).__TAURI_INVOKE__;
});

describe('App shell (invoke mode)', () => {
	// real-timer backoff (1s+2s reconnect) is close to the default 5s timeout and false-fails on slow machines; widened to 30s
	it('auto-connect failure enters exponential backoff reconnect; reloads data and autostarts scripts after recovery', { timeout: 30_000 }, async () => {
		let connectCalls = 0;
		const startCalls: string[] = [];
		const { render, waitFor, cleanup, logs, connection, scripts, App } = await fresh((cmd, args) => {
			switch (cmd) {
				case 'connect_ipc':
					connectCalls++;
					if (connectCalls <= 2) throw new Error('dial tcp 127.0.0.1: refused');
					return {};
				case 'get_ipc_state':
					return { connected: connectCalls > 2, endpoint: 'wingman' };
				case 'get_system_status':
					return { server: 'wingman', version: '1.0', uptime: 5, running_scripts: 1, paused: false };
				case 'get_profiles':
					return [{
						id: 'p1', name: 'autostart-profile', version: '1.0', description: '',
						window: { title: '', className: '', processName: '', exactMatch: false, fullscreen: false },
						colors: [], images: [], triggers: [],
						scripts: [{ name: 'auto.lua', path: 'scripts/auto.lua', autoStart: true, restartOnCrash: false, priority: 0 }],
						hotkeys: { start: ['F5'], stop: ['F6'], pause: ['F7'], emergencyStop: ['F12'] },
						settings: {},
					}];
				case 'get_active_profile':
					return { id: 'p1' };
				case 'get_scripts':
					return [{ id: 'auto.lua', name: 'auto.lua', path: 'scripts/auto.lua', size: 12, is_running: true, state: 'running', error: '', loaded_at: 1 }];
				case 'start_script':
					startCalls.push((args as any)?.id);
					return {};
				default:
					return {};
			}
		});

		try {
			render(App);

			// initial connect failure → warning log + reconnect scheduled (attempts=1, first retry after 1s)
			await waitFor(() => {
				expect(get(logs).some(e => e.type === 'warning' && e.message.includes('自动连接失败'))).toBe(true); // i18n-keep
			});
			expect(get(connection).ipc.state).toBe('reconnecting');
			expect(get(connection).ipc.attempts).toBe(1);

			// 1st reconnect (after 1s) fails → attempts=2 and backoff log recorded
			await waitFor(() => {
				expect(get(connection).ipc.attempts).toBe(2);
			});
			expect(get(logs).some(e => e.message.includes('自动重连失败（第 1 次）'))).toBe(true); // i18n-keep

			// 2nd reconnect (after 2s) succeeds → data reload + autostart scripts
			await waitFor(() => {
				expect(get(connection).ipc.state).toBe('connected');
			}, { timeout: 5000 });
			await waitFor(() => {
				expect(startCalls).toEqual(['auto.lua']);
			}, { timeout: 5000 });
			expect(get(logs).some(e => e.type === 'success' && e.message === '已自动启动脚本: auto.lua')).toBe(true); // i18n-keep
			expect(get(scripts).some(s => s.name === 'auto.lua')).toBe(true);
			// initial failure and backoff logs are still present
			expect(get(logs).some(e => e.type === 'warning' && e.message.includes('自动连接失败'))).toBe(true); // i18n-keep
		} finally {
			cleanup();
		}
	});
});
