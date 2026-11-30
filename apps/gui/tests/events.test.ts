import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';

const INVOKE_KEY = '__TAURI_INVOKE__';

/// Fetch the event poller and each store it consumes from the same module registry, so cross-references stay consistent
async function fresh() {
	vi.resetModules();
	const eventsMod = await import('$lib/stores/events');
	const triggersMod = await import('$lib/stores/triggers');
	const logsMod = await import('$lib/stores/logs');
	const scriptsMod = await import('$lib/stores/scripts');
	const connectionMod = await import('$lib/stores/connection');
	const settingsMod = await import('$lib/stores/settings');
	const updatesMod = await import('$lib/stores/updates');
	return {
		createEventPoller: eventsMod.createEventPoller,
		triggers: triggersMod.triggers,
		logs: logsMod.logs,
		scripts: scriptsMod.scripts,
		connection: connectionMod.connection,
		settings: settingsMod.settings,
		updates: updatesMod.updates,
	};
}

function event(method: string, payload: Record<string, any>, timestamp = 1700000000000) {
	return { method, payload, timestamp };
}

describe('events poller and event dispatch', () => {
	beforeEach(() => {
		delete (window as any)[INVOKE_KEY];
	});

	it('tick is a no-op without invoke', async () => {
		const { createEventPoller } = await fresh();
		const poller = createEventPoller();
		poller.start(); // tick returns directly when invoke is missing, no throw
		poller.stop();
	});

	it('start/stop: fetches once immediately then polls every 500ms; no fetch after stop', async () => {
		vi.useFakeTimers();
		try {
			const invokeMock = vi.fn(async () => ({ events: [], dropped: 0 }));
			(window as any)[INVOKE_KEY] = invokeMock;
			const { createEventPoller } = await fresh();
			const poller = createEventPoller();

			poller.start();
			await vi.advanceTimersByTimeAsync(0);
			expect(invokeMock).toHaveBeenCalledTimes(1);

			await vi.advanceTimersByTimeAsync(500);
			await vi.advanceTimersByTimeAsync(500);
			expect(invokeMock).toHaveBeenCalledTimes(3);

			poller.start(); // repeated start does not stack timers
			poller.stop();
			poller.stop(); // repeated stop is safe
			await vi.advanceTimersByTimeAsync(2000);
			expect(invokeMock).toHaveBeenCalledTimes(3);
		} finally {
			vi.useRealTimers();
		}
	});

	it('notifies logs when runtime returns a dropped count', async () => {
		(window as any)[INVOKE_KEY] = vi.fn(async () => ({ events: [], dropped: 7 }));
		const { createEventPoller, logs } = await fresh();
		const poller = createEventPoller();
		poller.start();
		await Promise.resolve();
		await Promise.resolve();
		expect(get(logs.dropped)).toBe(7);
		poller.stop();
	});

	it('invoke failure stays silent (retry next round)', async () => {
		(window as any)[INVOKE_KEY] = vi.fn(async () => { throw new Error('down'); });
		const { createEventPoller, logs } = await fresh();
		const poller = createEventPoller();
		poller.start();
		await Promise.resolve();
		await Promise.resolve();
		expect(get(logs)).toHaveLength(0);
		poller.stop();
	});

	it('one event handler throwing does not affect later events', async () => {
		(window as any)[INVOKE_KEY] = vi.fn(async () => ({
			events: [
				event('trigger.fired', { id: '1', name: 'T1' }),
				event('log.line', { message: 'after crash', level: 'info' }),
			],
		}));
		const { createEventPoller, triggers, logs, settings } = await fresh();
		settings.update({ logLevel: 'debug' });
		vi.spyOn(triggers, 'markFired').mockImplementation(() => {
			throw new Error('dispatch boom');
		});
		const poller = createEventPoller();
		poller.start();
		await Promise.resolve();
		await Promise.resolve();
		expect(get(logs).some(e => e.message === 'after crash')).toBe(true);
		poller.stop();
	});

	it('log.line: full level mapping table (trace/debug/err/error/critical/warn/warning/info/success/unknown)', async () => {
		const levels = ['trace', 'debug', 'err', 'error', 'critical', 'warn', 'warning', 'info', 'success', 'bogus'];
		(window as any)[INVOKE_KEY] = vi.fn(async () => ({
			events: levels.map(level => event('log.line', { message: `msg-${level}`, level })),
		}));
		const { createEventPoller, logs, settings } = await fresh();
		settings.update({ logLevel: 'debug' });
		const poller = createEventPoller();
		poller.start();
		await Promise.resolve();
		await Promise.resolve();
		poller.stop();

		const entries = get(logs);
		expect(entries.map(e => e.type)).toEqual([
			'debug', 'debug', 'error', 'error', 'error', 'warning', 'warning', 'info', 'success', 'info',
		]);
		expect(entries.every(e => e.source === 'runtime')).toBe(true);
		expect(entries[0].time).toBe(`[${new Date(1700000000000).toTimeString().split(' ')[0]}]`);
	});

	it('log.line: ignores a non-string message', async () => {
		(window as any)[INVOKE_KEY] = vi.fn(async () => ({
			events: [event('log.line', { message: 42 })],
		}));
		const { createEventPoller, logs, settings } = await fresh();
		settings.update({ logLevel: 'debug' });
		const poller = createEventPoller();
		poller.start();
		await Promise.resolve();
		await Promise.resolve();
		poller.stop();
		expect(get(logs)).toHaveLength(0);
	});

	it('trigger.fired: marks the hit; logs success when a name is present', async () => {
		(window as any)[INVOKE_KEY] = vi.fn(async () => ({
			events: [
				event('trigger.fired', { id: 't1', name: 'HP potion' }),
				event('trigger.fired', { id: 't2' }),
			],
		}));
		const { createEventPoller, triggers, logs, settings } = await fresh();
		settings.update({ logLevel: 'debug' });
		triggers.set([
			{ id: 't1', name: 'HP potion', enabled: true, condition: { type: 'color_found', value: '', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 10, interval: 1000 }, actions: [] },
			{ id: 't2', name: 'no-name-field', enabled: true, condition: { type: 'color_found', value: '', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 10, interval: 1000 }, actions: [] },
		]);
		const poller = createEventPoller();
		poller.start();
		await Promise.resolve();
		await Promise.resolve();
		poller.stop();

		const items = get(triggers);
		expect(items[0].last_triggered).toBe(true);
		expect(items[1].last_triggered).toBe(true);
		const messages = get(logs).map(e => e.message);
		expect(messages).toContain('触发器命中: HP potion'); // i18n-keep
		expect(messages.filter(m => m.startsWith('触发器命中'))).toHaveLength(1); // i18n-keep
	});

	it('script.state_changed: syncs script state and logs; error field passthrough', async () => {
		(window as any)[INVOKE_KEY] = vi.fn(async () => ({
			events: [
				event('script.state_changed', { id: 'a', state: 'paused' }),
				event('script.state_changed', { id: 'a', state: 'error', error: 'lua panic' }),
				event('script.state_changed', { id: 'a', state: 42 }),
			],
		}));
		const { createEventPoller, scripts, logs, settings } = await fresh();
		settings.update({ logLevel: 'debug' });
		scripts.set([
			{ id: 'a', name: 'a.lua', path: 'scripts/a.lua', size: 1, is_running: true, state: 'running', error: '', loaded_at: 0 },
		]);
		const poller = createEventPoller();
		poller.start();
		await Promise.resolve();
		await Promise.resolve();
		poller.stop();

		expect(get(scripts)[0]).toMatchObject({ state: 'error', is_running: false, error: 'lua panic' });
		const messages = get(logs).map(e => e.message);
		expect(messages).toContain('脚本状态变更: a → paused'); // i18n-keep
		expect(messages).toContain('脚本状态变更: a → error'); // i18n-keep
	});

	it('script.output: with id prefix, without id, empty output and non-string output', async () => {
		(window as any)[INVOKE_KEY] = vi.fn(async () => ({
			events: [
				event('script.output', { id: 'a', output: 'line1' }),
				event('script.output', { output: 'line2' }),
				event('script.output', { id: 'a', output: '' }),
				event('script.output', { id: 'a', output: 7 }),
			],
		}));
		const { createEventPoller, logs, settings } = await fresh();
		settings.update({ logLevel: 'debug' });
		const poller = createEventPoller();
		poller.start();
		await Promise.resolve();
		await Promise.resolve();
		poller.stop();

		const messages = get(logs).map(e => e.message);
		expect(messages).toEqual(['[a] line1', 'line2']);
	});

	it('connection.state_changed: connected→success, error→error, others→info; message optional', async () => {
		(window as any)[INVOKE_KEY] = vi.fn(async () => ({
			events: [
				event('connection.state_changed', { state: 'connected' }),
				event('connection.state_changed', { state: 'error', message: 'handshake failed' }),
				event('connection.state_changed', { state: 'reconnecting' }),
				event('connection.state_changed', { state: 9 }),
			],
		}));
		const { createEventPoller, logs, connection, settings } = await fresh();
		settings.update({ logLevel: 'debug' });
		const poller = createEventPoller();
		poller.start();
		await Promise.resolve();
		await Promise.resolve();
		poller.stop();

		const entries = get(logs);
		expect(entries.map(e => e.type)).toEqual(['success', 'error', 'info']);
		expect(entries[1].message).toBe('远程连接: error — handshake failed'); // i18n-keep
		// events are consumed in order; remote stays on the last valid state
		expect(get(connection).remote).toEqual({ state: 'reconnecting', message: '' });
	});

	it('connection.ipc_client: online/offline logs', async () => {
		(window as any)[INVOKE_KEY] = vi.fn(async () => ({
			events: [
				event('connection.ipc_client', { state: 'connected' }),
				event('connection.ipc_client', { state: 'disconnected' }),
				event('connection.ipc_client', { state: 1 }),
			],
		}));
		const { createEventPoller, logs, settings } = await fresh();
		settings.update({ logLevel: 'debug' });
		const poller = createEventPoller();
		poller.start();
		await Promise.resolve();
		await Promise.resolve();
		poller.stop();

		const entries = get(logs);
		expect(entries.map(e => e.message)).toEqual(['runtime IPC 客户端上线', 'runtime IPC 客户端下线']); // i18n-keep
		expect(entries.map(e => e.type)).toEqual(['success', 'warning']);
	});

	it('screenshot.frame and unknown methods are safely ignored', async () => {
		(window as any)[INVOKE_KEY] = vi.fn(async () => ({
			events: [
				event('screenshot.frame', { data: 'x' }),
				event('totally.unknown', { foo: 1 }),
			],
		}));
		const { createEventPoller, logs, settings } = await fresh();
		settings.update({ logLevel: 'debug' });
		const poller = createEventPoller();
		poller.start();
		await Promise.resolve();
		await Promise.resolve();
		poller.stop();
		expect(get(logs)).toHaveLength(0);
	});

	it('update.status_changed: payload assigned wholesale to the update state and logs the new version found', async () => {
		(window as any)[INVOKE_KEY] = vi.fn(async () => ({
			events: [
				event('update.status_changed', {
					enabled: true,
					available: true,
					downloading: false,
					downloaded: false,
					localVersion: '0.1.2',
					candidate: { version: '0.2.0', url: '/api/v1/update/download/1', sha256: '', size: 0, notes: '', mandatory: false, fileName: 'wingman-0.2.0.exe' },
					downloadPath: '',
					lastCheckMs: 1700000000000,
					lastError: '',
				}),
			],
		}));
		const { createEventPoller, logs, settings, updates } = await fresh();
		settings.update({ logLevel: 'debug' });
		const poller = createEventPoller();
		poller.start();
		await Promise.resolve();
		await Promise.resolve();
		poller.stop();
		expect(get(updates)).toMatchObject({ available: true, localVersion: '0.1.2' });
		expect(get(updates).candidate.version).toBe('0.2.0');
		expect(get(logs).some(e => e.message.includes('发现新版本 0.2.0') && e.type === 'success')).toBe(true); // i18n-keep
	});

	it('tray.*: forwards tray_control (string text passthrough, non-string → null) and logs', async () => {
		(window as any)[INVOKE_KEY] = vi.fn(async (cmd: string) => {
			if (cmd === 'drain_events') {
				return {
					events: [
						event('tray.show', {}),
						event('tray.badge', { text: '3' }),
						event('tray.tooltip', { text: 'Running: backup' }),
						event('tray.hide', { text: 42 }),
					],
				};
			}
			return undefined;
		});
		const { createEventPoller, logs, settings } = await fresh();
		const invoke = (window as any)[INVOKE_KEY];
		settings.update({ logLevel: 'debug' });
		const poller = createEventPoller();
		poller.start();
		await new Promise(r => setTimeout(r, 0));
		poller.stop();

		expect(invoke).toHaveBeenCalledWith('tray_control', { action: 'show', text: null });
		expect(invoke).toHaveBeenCalledWith('tray_control', { action: 'badge', text: '3' });
		expect(invoke).toHaveBeenCalledWith('tray_control', { action: 'tooltip', text: 'Running: backup' });
		expect(invoke).toHaveBeenCalledWith('tray_control', { action: 'hide', text: null });
		const messages = get(logs).map(e => e.message);
		expect(messages).toContain('托盘: show'); // i18n-keep
		expect(messages).toContain('托盘: badge（3）'); // i18n-keep
		expect(messages).toContain('托盘: tooltip（Running: backup）'); // i18n-keep
		expect(messages).toContain('托盘: hide'); // i18n-keep
	});

	it('tray.*: non-Tauri environment (no invoke) only logs, no throw', async () => {
		(window as any)[INVOKE_KEY] = vi.fn(async () => ({
			events: [event('tray.show', { text: 'x' })],
		}));
		const { createEventPoller, logs, settings } = await fresh();
		settings.update({ logLevel: 'debug' });
		const poller = createEventPoller();
		poller.start();
		await Promise.resolve();
		await Promise.resolve();
		poller.stop();
		const messages = get(logs).map(e => e.message);
		expect(messages).toEqual(['托盘: show（x）']); // i18n-keep
	});

	it('tray.*: logs an error when tray_control fails', async () => {
		(window as any)[INVOKE_KEY] = vi.fn(async (cmd: string) => {
			if (cmd === 'drain_events') {
				return { events: [event('tray.badge', { text: '9' })] };
			}
			throw new Error('tray not initialized');
		});
		const { createEventPoller, logs, settings } = await fresh();
		settings.update({ logLevel: 'debug' });
		const poller = createEventPoller();
		poller.start();
		await new Promise(r => setTimeout(r, 0));
		poller.stop();

		const entries = get(logs);
		expect(entries.some(e => e.type === 'error' && e.message.includes('托盘控制失败'))).toBe(true); // i18n-keep
		expect(entries.some(e => e.message === '托盘: badge（9）')).toBe(true); // i18n-keep
	});
});
