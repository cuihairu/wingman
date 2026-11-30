import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';

/**
 * App shell group 2 (invoke mode): first direct-connect success log, autoStart-off guard,
 * autostart script failure path, 5s heartbeat silence and disconnect log.
 * See app-invoke.test.ts for the backoff-reconnect main path.
 */

type Rtl = typeof import('@testing-library/svelte');

let rtl: Rtl;
let get: typeof import('svelte/store').get;

async function fresh(
	handler: (cmd: string, args?: Record<string, unknown>) => unknown,
	opts: { autoStart?: boolean } = {},
) {
	vi.resetModules();
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	localStorage.setItem('wingman-settings', JSON.stringify({ autoStart: opts.autoStart ?? false }));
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

const PROFILE_WITH_AUTOSTART = [{
	id: 'p1', name: 'autostart-profile', version: '1.0', description: '',
	window: { title: '', className: '', processName: '', exactMatch: false, fullscreen: false },
	colors: [], images: [], triggers: [],
	scripts: [{ name: 'auto.lua', path: 'scripts/auto.lua', autoStart: true, restartOnCrash: false, priority: 0 }],
	hotkeys: { start: ['F5'], stop: ['F6'], pause: ['F7'], emergencyStop: ['F12'] },
	settings: {},
}];

describe('App shell (invoke mode) group 2', () => {
	it('first direct connect succeeds: success log, no autostart when autoStart is off', { timeout: 20_000 }, async () => {
		const startCalls: string[] = [];
		const { render, waitFor, cleanup, logs, connection, App } = await fresh((cmd, args) => {
			switch (cmd) {
				case 'connect_ipc': return {};
				case 'get_ipc_state': return { connected: true, endpoint: 'wingman' };
				case 'get_system_status':
					return { server: 'wingman', version: '1.0', uptime: 5, running_scripts: 0, paused: false };
				case 'get_profiles': return PROFILE_WITH_AUTOSTART;
				case 'get_active_profile': return { id: 'p1' };
				case 'get_scripts': return [];
				case 'start_script':
					startCalls.push((args as any)?.id);
					return {};
				default: return {};
			}
		}, { autoStart: false });

		try {
			render(App);
			await waitFor(() => {
				expect(get(logs).some(e => e.type === 'success' && e.message === '已自动连接到本地 runtime IPC')).toBe(true); // i18n-keep
			});
			expect(get(connection).ipc.state).toBe('connected');
			// autoStart=false → autoStartProfileScripts returns early, no start_script issued
			await new Promise(r => setTimeout(r, 300));
			expect(startCalls).toEqual([]);
			expect(get(logs).some(e => e.message.includes('已自动启动脚本'))).toBe(false); // i18n-keep
		} finally {
			cleanup();
		}
	});

	it('autostart script start failure logs an error', { timeout: 20_000 }, async () => {
		const { render, waitFor, cleanup, logs, App } = await fresh((cmd) => {
			switch (cmd) {
				case 'connect_ipc': return {};
				case 'get_ipc_state': return { connected: true, endpoint: 'wingman' };
				case 'get_system_status':
					return { server: 'wingman', version: '1.0', uptime: 5, running_scripts: 0, paused: false };
				case 'get_profiles': return PROFILE_WITH_AUTOSTART;
				case 'get_active_profile': return { id: 'p1' };
				case 'get_scripts': return [];
				case 'start_script': throw new Error('script load error');
				default: return {};
			}
		}, { autoStart: true });

		try {
			render(App);
			await waitFor(() => {
				expect(get(logs).some(e => e.type === 'error' && e.message.includes('自动启动脚本失败 auto.lua'))).toBe(true); // i18n-keep
			});
		} finally {
			cleanup();
		}
	});

	it('heartbeat: tick while disconnected returns silently', { timeout: 20_000 }, async () => {
		const { render, waitFor, cleanup, logs, App } = await fresh(() => {
			throw new Error('ipc nowhere');
		});

		try {
			render(App);
			await waitFor(() => {
				expect(get(logs).some(e => e.message.includes('自动连接失败'))).toBe(true); // i18n-keep
			});
			// still disconnected at the 5s heartbeat tick → silent (no "connection lost" log)
			await new Promise(r => setTimeout(r, 5400));
			expect(get(logs).some(e => e.message.includes('与本地 runtime 的连接中断'))).toBe(false); // i18n-keep
		} finally {
			cleanup();
		}
	});

	it('heartbeat: refresh success while connected stays silent (no disconnect log)', { timeout: 20_000 }, async () => {
		const { render, waitFor, cleanup, logs, connection, App } = await fresh((cmd) => {
			switch (cmd) {
				case 'connect_ipc': return {};
				case 'get_ipc_state': return { connected: true, endpoint: 'wingman' };
				case 'get_system_status':
					return { server: 'wingman', version: '1.0', uptime: 5, running_scripts: 0, paused: false };
				case 'get_profiles': return [];
				case 'get_active_profile': return null;
				case 'get_scripts': return [];
				default: return {};
			}
		});

		try {
			render(App);
			await waitFor(() => {
				expect(get(connection).ipc.state).toBe('connected');
			});
			// heartbeat tick refresh succeeds with status → !status takes the else side, no disconnect log
			await new Promise(r => setTimeout(r, 5400));
			expect(get(logs).some(e => e.message.includes('与本地 runtime 的连接中断'))).toBe(false); // i18n-keep
		} finally {
			cleanup();
		}
	});

	it('heartbeat: refresh failure while connected writes disconnect log', { timeout: 20_000 }, async () => {
		let statusOk = true;
		const { render, waitFor, cleanup, logs, connection, App } = await fresh((cmd) => {
			switch (cmd) {
				case 'connect_ipc': return {};
				case 'get_ipc_state': return { connected: true, endpoint: 'wingman' };
				case 'get_system_status': {
					if (!statusOk) throw new Error('status down');
					return { server: 'wingman', version: '1.0', uptime: 5, running_scripts: 0, paused: false };
				}
				case 'get_profiles': return [];
				case 'get_active_profile': return null;
				case 'get_scripts': return [];
				default: return {};
			}
		});

		try {
			render(App);
			await waitFor(() => {
				expect(get(connection).ipc.state).toBe('connected');
			});
			// let the dashboard's 3s auto refresh finish one round so the 5s heartbeat tick is the first failing refresh
			await new Promise(r => setTimeout(r, 3600));
			statusOk = false;
			await waitFor(() => {
				expect(get(logs).some(e => e.message.includes('与本地 runtime 的连接中断'))).toBe(true); // i18n-keep
			}, { timeout: 8000 });
		} finally {
			cleanup();
		}
	});
});
