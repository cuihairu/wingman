import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';

/**
 * Stores invoke group 2: connection endpoint fallback chain and return-value fallbacks,
 * empty profiles/scripts list responses, missing macros eventCount, and level-less event logs.
 */

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
});

afterEach(() => {
	vi.restoreAllMocks();
	delete (window as any).__TAURI_INVOKE__;
});

async function freshInvoke(handler: (cmd: string, args?: Record<string, unknown>) => unknown) {
	vi.resetModules();
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	(window as any).__TAURI_INVOKE__ = vi.fn(handler);
	const mods = {
		connection: await import('$lib/stores/connection'),
		settings: await import('$lib/stores/settings'),
		profiles: await import('$lib/stores/profiles'),
		scripts: await import('$lib/stores/scripts'),
		macros: await import('$lib/stores/macros'),
	};
	return mods;
}

describe('connection invoke fallbacks', () => {
	it('uses settings.ipcEndpoint when connect is called without arguments', async () => {
		const endpoints: unknown[] = [];
		const { connection, settings } = await freshInvoke((cmd, args) => {
			if (cmd === 'connect_ipc') {
				endpoints.push(args?.endpoint);
				return {};
			}
			if (cmd === 'get_system_status') return { server: 'wingman', version: '1.0', uptime: 0, running_scripts: 0, paused: false };
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'custom.sock' };
			return {};
		});
		settings.settings.update({ ipcEndpoint: 'custom.sock' });
		await connection.connection.connect();
		expect(endpoints).toContain('custom.sock');
	});

	it('counts 0 when stop_active_profile returns nothing', async () => {
		const { connection } = await freshInvoke((cmd) => {
			if (cmd === 'stop_active_profile_scripts') return undefined;
			return {};
		});
		const stopped = await connection.connection.stopActiveProfile();
		expect(stopped).toBe(0);
	});

	it('keeps the previous version when the get_system_status version is an empty string', async () => {
		const { connection } = await freshInvoke((cmd) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'get_system_status') {
				return { server: 'wingman', version: '', uptime: 0, running_scripts: 0, paused: false };
			}
			if (cmd === 'get_ipc_state') return { connected: false, endpoint: '' };
			return {};
		});
		await connection.connection.connect();
		const before = get(connection.connection).version;
		const status = await connection.connection.refresh();
		expect(status?.version).toBe('');
		expect(get(connection.connection).version).toBe(before);
	});
});

describe('profiles/scripts empty list responses', () => {
	it('yields an empty list when get_profiles returns null', async () => {
		const { profiles } = await freshInvoke((cmd) => {
			if (cmd === 'get_profiles') return null;
			return {};
		});
		await profiles.profiles.load();
		expect(get(profiles.profiles)).toHaveLength(0);
	});

	it('yields an empty list when get_scripts returns null', async () => {
		const { scripts } = await freshInvoke((cmd) => {
			if (cmd === 'get_scripts') return null;
			return {};
		});
		await scripts.scripts.load();
		expect(get(scripts.scripts)).toHaveLength(0);
	});
});

describe('macros missing eventCount', () => {
	it('counts 0 when the macro_load response omits eventCount', async () => {
		const { macros } = await freshInvoke((cmd) => {
			if (cmd === 'macro_load') return {};
			return {};
		});
		const ok = await macros.macros.load('m.lua');
		expect(ok).toBe(true);
		expect(get(macros.macros).eventCount).toBe(0);
	});
});

describe('events level-less log falls back to info', () => {
	it('records a log.line event missing its level field as info', async () => {
		await freshInvoke((cmd) => {
			if (cmd === 'drain_events') {
				return { events: [{ method: 'log.line', payload: { message: 'Level-less log' }, timestamp: Date.now() }] };
			}
			return { events: [] };
		});
		const eventsMod = await import('$lib/stores/events');
		const { logs } = await import('$lib/stores/logs');
		const poller = eventsMod.createEventPoller();
		poller.start();
		await new Promise(r => setTimeout(r, 100));
		poller.stop();
		const entry = get(logs).find(e => e.message === 'Level-less log');
		expect(entry).toBeTruthy();
		expect(entry!.type).toBe('info');
	});
});
