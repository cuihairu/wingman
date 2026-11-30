import { describe, it, expect, vi } from 'vitest';
import { get } from 'svelte/store';

type ConnectionStore = Awaited<typeof import('$lib/stores/connection')>['connection'];
type ConnectionState = ReturnType<typeof get<ConnectionStore>>;

const INVOKE_KEY = '__TAURI_INVOKE__';

/// Reload the connection store with a controllable invoke mock (invoke's first argument is the command name string)
async function freshStore(handler: (command: string, args?: Record<string, unknown>) => unknown): Promise<ConnectionStore> {
	vi.resetModules();
	(window as any)[INVOKE_KEY] = vi.fn(handler);
	const mod = await import('$lib/stores/connection');
	return mod.connection;
}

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

describe('connection store remote link state merge (IPC connection state improvements)', () => {

	it('refresh() merges system.getStatus remote_state; stale-event issue corrected by heartbeat', async () => {
		let remoteState = 'connected';
		const store = await freshStore((command) => {
			if (command === 'connect_ipc') return {};
			if (command === 'get_ipc_state') return { connected: true, endpoint: 'unix:/tmp/w' };
			if (command === 'get_system_status') return statusPayload({ remote_state: remoteState });
			return {};
		});

		await store.connect('wingman');
		expect(get(store).remote?.state).toBe('connected');

		// remote link dropped on the runtime side: the next heartbeat (refresh) corrects the badge
		remoteState = 'disconnected';
		await store.refresh();
		expect(get(store).remote?.state).toBe('disconnected');
	});

	it('refresh() records the runtime-view ipc_client_connected; falls back to null when a legacy runtime omits the field', async () => {
		let ipcClient: boolean | null = true;
		const store = await freshStore((command) => {
			if (command === 'get_system_status')
				return statusPayload(
					ipcClient === null ? {} : { ipc_client_connected: ipcClient, remote_state: 'connected' },
				);
			return {};
		});

		await store.refresh();
		expect(get(store).runtimeView.ipcClientConnected).toBe(true);

		ipcClient = false;
		await store.refresh();
		expect(get(store).runtimeView.ipcClientConnected).toBe(false);

		ipcClient = null; // legacy runtime does not report this field
		await store.refresh();
		expect(get(store).runtimeView.ipcClientConnected).toBeNull();
	});

	it('heartbeat failure clears remote state and enters error + auto reconnect scheduling', async () => {
		let fail = false;
		const store = await freshStore((command) => {
			if (command === 'connect_ipc') return {};
			if (command === 'get_ipc_state') return { connected: true, endpoint: 'unix:/tmp/w' };
			if (command === 'get_system_status') {
				if (fail) throw new Error('IPC read timeout');
				return statusPayload({ remote_state: 'connected' });
			}
			return {};
		});

		await store.connect('wingman');
		expect(get(store).remote?.state).toBe('connected');

		fail = true;
		const result = await store.refresh();
		expect(result).toBeNull();
		const state: ConnectionState = get(store);
		// error is transient: migrated to reconnecting by scheduleReconnect within the same tick
		expect(['error', 'reconnecting']).toContain(state.ipc.state);
		expect(state.ipc.message).toContain('IPC read timeout');
		expect(state.remote).toBeNull(); // remote state unknown after disconnect; cleared to avoid staleness
		expect(state.ipc.attempts).toBeGreaterThan(0); // reconnect scheduled
	});

	it('handshake (connect) fills remote state, so no need to wait for events after a GUI restart', async () => {
		const store = await freshStore((command) => {
			if (command === 'connect_ipc') return {};
			if (command === 'get_ipc_state') return { connected: true, endpoint: 'unix:/tmp/w' };
			if (command === 'get_system_status')
				return statusPayload({ remote_state: 'reconnecting' });
			return {};
		});

		await store.connect('wingman');
		expect(get(store).remote?.state).toBe('reconnecting');
		expect(get(store).version).toBe('1.2.3');
	});
});
