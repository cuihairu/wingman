import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';

type ConnectionStore = Awaited<typeof import('$lib/stores/connection')>['connection'];
type ConnectionState = ReturnType<typeof get<ConnectionStore>>;

const INVOKE_KEY = '__TAURI_INVOKE__';

function statusPayload(extra: Record<string, unknown> = {}) {
	return {
		server: 'wingman',
		version: '1.2.3',
		uptime: 10,
		running_scripts: 0,
		paused: false,
		...extra,
	};
}

async function fresh(handler: ((cmd: string, args?: Record<string, unknown>) => unknown) | null) {
	vi.resetModules();
	/// Earlier cases in this file persist settings to localStorage; it must be cleared before loading the store
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	if (handler) {
		(window as any)[INVOKE_KEY] = vi.fn(handler);
	} else {
		delete (window as any)[INVOKE_KEY];
	}
	const connMod = await import('$lib/stores/connection');
	const logsMod = await import('$lib/stores/logs');
	const settingsMod = await import('$lib/stores/settings');
	return {
		connection: connMod.connection,
		logs: logsMod.logs,
		settings: settingsMod.settings,
		invokeMock: (window as any)[INVOKE_KEY] as ReturnType<typeof vi.fn> | undefined,
	};
}

beforeEach(() => {
	vi.useFakeTimers();
});

afterEach(() => {
	vi.clearAllTimers();
	vi.useRealTimers();
	delete (window as any)[INVOKE_KEY];
});

describe('connection store (dev mode, no __TAURI_INVOKE__)', () => {
	it('connect simulates connected and writes the dev version', async () => {
		const { connection } = await fresh(null);
		await connection.connect();
		const state = get(connection);
		expect(state.ipc.state).toBe('connected');
		expect(state.version).toBe('wingman 0.1.0 (dev)');
		expect(state.ipc.lastConnectedAt).not.toBeNull();

		await connection.connect();
		expect(get(connection).version).toBe('wingman 0.1.0 (dev)'); // not overwritten again after the first time
	});

	it('togglePause toggles paused locally', async () => {
		const { connection } = await fresh(null);
		await connection.togglePause();
		expect(get(connection).paused).toBe(true);
		await connection.togglePause();
		expect(get(connection).paused).toBe(false);
	});

	it('stopAll/startActiveProfile/stopActiveProfile return 0 in dev', async () => {
		const { connection } = await fresh(null);
		await expect(connection.stopAll()).resolves.toBe(0);
		await expect(connection.startActiveProfile()).resolves.toBe(0);
		await expect(connection.stopActiveProfile()).resolves.toBe(0);
	});

	it('dev refresh returns a local status snapshot (paused passthrough)', async () => {
		const { connection } = await fresh(null);
		await connection.togglePause();
		const status = await connection.refresh();
		expect(status).toMatchObject({
			server: 'wingman',
			version: 'wingman 0.1.0 (dev)',
			paused: true,
		});
	});
});

describe('connection store (invoke mode)', () => {
	it('connect success: state/version/endpoint/remote/runtime view filled, reconnect hook fired', async () => {
		let hookCalls = 0;
		const { connection } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'unix:/tmp/sock' };
			if (cmd === 'get_system_status') return statusPayload({ remote_state: 'connected', ipc_client_connected: true });
			return {};
		});
		connection.onReconnected(async () => { hookCalls += 1; });

		await connection.connect('wingman');
		const state: ConnectionState = get(connection);
		expect(state.ipc.state).toBe('connected');
		expect(state.ipcEndpoint).toBe('unix:/tmp/sock');
		expect(state.version).toBe('1.2.3');
		expect(state.remote?.state).toBe('connected');
		expect(state.runtimeView.ipcClientConnected).toBe(true);
		expect(hookCalls).toBe(1);
	});

	it('reconnect hook throwing logs a warning without affecting connect success', async () => {
		const { connection, logs } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'e' };
			if (cmd === 'get_system_status') return statusPayload();
			return {};
		});
		connection.onReconnected(async () => { throw new Error('reload boom'); });
		await connection.connect();
		expect(get(connection).ipc.state).toBe('connected');
		expect(get(logs).some(e => e.message.includes('连接后数据加载失败: reload boom') && e.type === 'warning')).toBe(true); // i18n-keep
	});

	it('connect failure: throws, enters error and records the message', async () => {
		const { connection } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') throw new Error('connect refused');
			return {};
		});
		await expect(connection.connect()).rejects.toThrow('connect refused');
		const state = get(connection);
		expect(state.ipc.state).toBe('error');
		expect(state.ipc.message).toBe('connect refused');
		expect(state.ipc.lastErrorAt).not.toBeNull();
	});

	it('concurrent connects share one promise (connect_ipc called once)', async () => {
		const { connection, invokeMock } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'e' };
			if (cmd === 'get_system_status') return statusPayload();
			return {};
		});
		await Promise.all([connection.connect(), connection.connect()]);
		const calls = invokeMock!.mock.calls.filter(([cmd]: string[]) => cmd === 'connect_ipc');
		expect(calls).toHaveLength(1);
	});

	it('connect without endpoint uses settings.ipcEndpoint', async () => {
		const { connection, settings, invokeMock } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'get_ipc_state') return { connected: false, endpoint: '' };
			if (cmd === 'get_system_status') return statusPayload();
			return {};
		});
		settings.update({ ipcEndpoint: 'from-settings' });
		await connection.connect();
		expect(invokeMock).toHaveBeenCalledWith('connect_ipc', { endpoint: 'from-settings' });
		// do not overwrite the user endpoint when get_ipc_state reports disconnected
		expect(get(connection).ipcEndpoint).toBe('from-settings');
	});

	it('refreshEndpoint failure is only ignored; connection unaffected', async () => {
		const { connection } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'get_ipc_state') throw new Error('diag boom');
			if (cmd === 'get_system_status') return statusPayload({ version: '' });
			return {};
		});
		await connection.connect();
		const state = get(connection);
		expect(state.ipc.state).toBe('connected');
		expect(state.version).toBe('-'); // keep the old value when status.version is an empty string
	});

	it('refresh without remote_state keeps the previous remote', async () => {
		let withRemote = true;
		const { connection } = await fresh((cmd) => {
			if (cmd === 'get_system_status') {
				return statusPayload(withRemote ? { remote_state: 'connected' } : {});
			}
			return {};
		});
		await connection.refresh();
		expect(get(connection).remote?.state).toBe('connected');

		withRemote = false;
		await connection.refresh();
		expect(get(connection).remote?.state).toBe('connected'); // not cleared while the event is stale; wait for the heartbeat to correct it
	});

	it('refresh failure: returns null, clears remote, enters auto reconnect (1s backoff)', async () => {
		let fail = false;
		const { connection, logs } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'e' };
			if (cmd === 'get_system_status') {
				if (fail) throw new Error('IPC read timeout');
				return statusPayload({ remote_state: 'connected' });
			}
			return {};
		});

		await connection.connect();
		fail = true;
		await expect(connection.refresh()).resolves.toBeNull();

		const state = get(connection);
		expect(state.ipc.state).toBe('reconnecting');
		expect(state.ipc.attempts).toBe(1);
		expect(state.remote).toBeNull();

		// first auto reconnect (after 1s), still failing: log a warning and keep scheduling
		await vi.advanceTimersByTimeAsync(1000);
		expect(get(connection).ipc.attempts).toBe(2);
		const warnings = get(logs).filter(e => e.type === 'warning').map(e => e.message);
		expect(warnings).toEqual(['自动重连失败（第 1 次）: IPC read timeout']); // i18n-keep
	});

	it('reconnect failure logged on the 1st and 5th attempts (avoid spam)', async () => {
		const { connection, logs } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') throw new Error('still down');
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'e' };
			if (cmd === 'get_system_status') return statusPayload();
			return {};
		});

		// initial connect failure → error (no auto scheduling; scheduleReconnect is called by App)
		await expect(connection.connect()).rejects.toThrow('still down');
		connection.scheduleReconnect();

		// backoff 1s + 2s + 4s + 8s + 16s = attempts 1~5
		await vi.advanceTimersByTimeAsync(31_000);
		const warnings = get(logs).filter(e => e.type === 'warning').map(e => e.message);
		expect(warnings).toEqual([
			'自动重连失败（第 1 次）: still down', // i18n-keep
			'自动重连失败（第 5 次）: still down', // i18n-keep
		]);
	});

	it('settings.autoReconnect=false does not schedule a reconnect after heartbeat failure', async () => {
		let fail = false;
		const { connection, settings } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'e' };
			if (cmd === 'get_system_status') {
				if (fail) throw new Error('down');
				return statusPayload();
			}
			return {};
		});
		settings.update({ autoReconnect: false });

		await connection.connect();
		fail = true;
		await connection.refresh();
		expect(get(connection).ipc.state).toBe('error');

		await vi.advanceTimersByTimeAsync(60_000);
		expect(get(connection).ipc.attempts).toBe(0);
		expect(get(connection).ipc.state).toBe('error');
	});

	it('scheduleReconnect is idempotent: skips when already scheduled', async () => {
		let fail = false;
		const { connection } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'e' };
			if (cmd === 'get_system_status') {
				if (fail) throw new Error('down');
				return statusPayload();
			}
			return {};
		});
		await connection.connect();
		fail = true;
		await connection.refresh();
		expect(get(connection).ipc.attempts).toBe(1);

		connection.scheduleReconnect(); // timer already pending, skip
		expect(get(connection).ipc.attempts).toBe(1);
	});

	it('after manual disconnect, heartbeat failure does not auto-reconnect', async () => {
		let fail = false;
		const { connection, invokeMock } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'disconnect_ipc') return {};
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'e' };
			if (cmd === 'get_system_status') {
				if (fail) throw new Error('down');
				return statusPayload();
			}
			return {};
		});
		await connection.connect();
		await connection.disconnect();
		expect(invokeMock).toHaveBeenCalledWith('disconnect_ipc');
		expect(get(connection).ipc.state).toBe('disconnected');

		fail = true;
		await connection.refresh();
		expect(get(connection).ipc.state).toBe('error');
		await vi.advanceTimersByTimeAsync(60_000);
		expect(get(connection).ipc.attempts).toBe(0);
	});

	it('state reset completes even when disconnect_ipc throws', async () => {
		const { connection } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'disconnect_ipc') throw new Error('ipc channel gone');
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'e' };
			if (cmd === 'get_system_status') return statusPayload();
			return {};
		});
		await connection.connect();
		await expect(connection.disconnect()).resolves.toBeUndefined();
		expect(get(connection).ipc.state).toBe('disconnected');
	});

	it('retryNow clears backoff and reconnects immediately', async () => {
		let fail = false;
		const { connection } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'e' };
			if (cmd === 'get_system_status') {
				if (fail) throw new Error('down');
				return statusPayload();
			}
			return {};
		});
		await connection.connect();
		fail = true;
		await connection.refresh();
		expect(get(connection).ipc.state).toBe('reconnecting');

		fail = false;
		await connection.retryNow();
		const state = get(connection);
		expect(state.ipc.state).toBe('connected');
		expect(state.ipc.attempts).toBe(0);
	});

	it('setRemoteState updates the remote link state directly', async () => {
		const { connection } = await fresh(null);
		connection.setRemoteState('reconnecting', 'heartbeat lost');
		expect(get(connection).remote).toEqual({ state: 'reconnecting', message: 'heartbeat lost' });
	});

	it('togglePause goes through the backend and syncs paused', async () => {
		let backendPaused = false;
		const { connection } = await fresh((cmd) => {
			if (cmd === 'toggle_pause') { backendPaused = !backendPaused; return backendPaused; }
			return null;
		});
		await expect(connection.togglePause()).resolves.toBeUndefined();
		expect(get(connection).paused).toBe(true);
		await connection.togglePause();
		expect(get(connection).paused).toBe(false);
	});

	it('stopAll/startActiveProfile/stopActiveProfile go through the backend and reset paused', async () => {
		const { connection } = await fresh((cmd) => {
			if (cmd === 'stop_all') return 5;
			if (cmd === 'start_active_profile_scripts') return ['a', 'b'];
			if (cmd === 'stop_active_profile_scripts') return 3;
			return null;
		});
		await expect(connection.stopAll()).resolves.toBe(5);
		await expect(connection.startActiveProfile()).resolves.toBe(2);
		await expect(connection.stopActiveProfile()).resolves.toBe(3);
		expect(get(connection).paused).toBe(false);
	});

	it('startActiveProfile treats a non-array backend return as 0; stopAll empty return as 0', async () => {
		const { connection } = await fresh((cmd) => {
			if (cmd === 'stop_all') return null;
			if (cmd === 'start_active_profile_scripts') return 'not-an-array';
			return null;
		});
		await expect(connection.stopAll()).resolves.toBe(0);
		await expect(connection.startActiveProfile()).resolves.toBe(0);
	});

	it('refresh success: updates version/paused/remote/runtime view', async () => {
		const { connection } = await fresh((cmd) => {
			if (cmd === 'get_system_status') return statusPayload({ paused: true, remote_state: 'reconnecting', ipc_client_connected: false });
			return {};
		});
		const status = await connection.refresh();
		expect(status).toMatchObject({ version: '1.2.3', paused: true });
		const state = get(connection);
		expect(state.paused).toBe(true);
		expect(state.remote?.state).toBe('reconnecting');
		expect(state.runtimeView.ipcClientConnected).toBe(false);
	});
});
