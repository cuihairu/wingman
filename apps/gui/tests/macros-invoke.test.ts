import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';

/**
 * Macro store invoke path: success and failure paths for record/stop/play/save/load/clear,
 * guard early-return without invoke, refresh empty response and swallowed errors, stop ?? 0 fallback.
 */

async function fresh(handler: (cmd: string, args?: Record<string, unknown>) => unknown) {
	vi.resetModules();
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	(window as any).__TAURI_INVOKE__ = vi.fn(handler);
	const macrosMod = await import('$lib/stores/macros');
	const logsMod = await import('$lib/stores/logs');
	return { macros: macrosMod.macros, logs: logsMod.logs };
}

async function devMode() {
	vi.resetModules();
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	delete (window as any).__TAURI_INVOKE__;
	const macrosMod = await import('$lib/stores/macros');
	return macrosMod.macros;
}

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
});

afterEach(() => {
	vi.restoreAllMocks();
	delete (window as any).__TAURI_INVOKE__;
});

describe('macro store: invoke success paths', () => {
	it('record sets recording and writes a log on success', async () => {
		const { macros, logs } = await fresh((cmd) => {
			if (cmd === 'macro_record') return {};
			return {};
		});
		await macros.record();
		expect(get(macros).recording).toBe(true);
		expect(get(logs).some(e => e.message === '开始录制宏' && e.type === 'info')).toBe(true); // i18n-keep
	});

	it('stop returns the event count and writes a success log', async () => {
		const { macros, logs } = await fresh((cmd) => {
			if (cmd === 'macro_stop') return { eventCount: 7 };
			return {};
		});
		const count = await macros.stop();
		expect(count).toBe(7);
		expect(get(macros)).toMatchObject({ recording: false, eventCount: 7 });
		expect(get(logs).some(e => e.message === '停止录制，捕获 7 个事件' && e.type === 'success')).toBe(true); // i18n-keep
	});

	it('stop falls back to 0 when the response lacks eventCount', async () => {
		const { macros } = await fresh((cmd) => {
			if (cmd === 'macro_stop') return {};
			return {};
		});
		const count = await macros.stop();
		expect(count).toBe(0);
		expect(get(macros).eventCount).toBe(0);
	});

	it('play writes a playback-complete log on success', async () => {
		const calls: Array<[string, Record<string, unknown> | undefined]> = [];
		const { macros, logs } = await fresh((cmd, args) => {
			calls.push([cmd, args]);
			return {};
		});
		await macros.play(50, 3);
		expect(calls).toContainEqual(['macro_play', { speed: 50, repeat: 3 }]);
		expect(get(logs).some(e => e.message === '宏回放完成' && e.type === 'success')).toBe(true); // i18n-keep
	});

	it('save returns true and writes a log on success', async () => {
		const { macros, logs } = await fresh(() => ({}));
		await expect(macros.save('m.json')).resolves.toBe(true);
		expect(get(logs).some(e => e.message === '宏已保存: m.json' && e.type === 'success')).toBe(true); // i18n-keep
	});

	it('load sets eventCount and returns true on success', async () => {
		const { macros, logs } = await fresh((cmd) => {
			if (cmd === 'macro_load') return { eventCount: 4 };
			return {};
		});
		await expect(macros.load('m.json')).resolves.toBe(true);
		expect(get(macros).eventCount).toBe(4);
		expect(get(logs).some(e => e.message === '宏已载入: m.json' && e.type === 'success')).toBe(true); // i18n-keep
	});

	it('clear resets the event count on success', async () => {
		const { macros, logs } = await fresh(() => ({}));
		await macros.clear();
		expect(get(macros).eventCount).toBe(0);
		expect(get(logs).some(e => e.message === '已清空录制' && e.type === 'info')).toBe(true); // i18n-keep
	});

	it('refresh updates the store with the returned status', async () => {
		const { macros } = await fresh((cmd) => {
			if (cmd === 'macro_status') return { recording: true, paused: false, eventCount: 9 };
			return {};
		});
		await macros.refresh();
		expect(get(macros)).toEqual({ recording: true, paused: false, eventCount: 9 });
	});

	it('refresh keeps the current state on an empty response', async () => {
		const { macros } = await fresh((cmd) => {
			if (cmd === 'macro_status') return null;
			return {};
		});
		await macros.refresh();
		expect(get(macros)).toEqual({ recording: false, paused: false, eventCount: 0 });
	});
});

describe('macro store: invoke failure paths', () => {
	it('record writes an error log on failure', async () => {
		const { macros, logs } = await fresh(() => { throw new Error('hook busy'); });
		await macros.record();
		expect(get(macros).recording).toBe(false);
		expect(get(logs).some(e => e.type === 'error' && e.message.includes('hook busy'))).toBe(true);
	});

	it('stop returns 0 and writes an error log on failure', async () => {
		const { macros, logs } = await fresh(() => { throw new Error('not recording'); });
		await expect(macros.stop()).resolves.toBe(0);
		expect(get(logs).some(e => e.type === 'error' && e.message.includes('not recording'))).toBe(true);
	});

	it('play writes an error log on failure', async () => {
		const { logs } = await fresh(() => { throw new Error('no events'); });
		const { macros } = { macros: await import('$lib/stores/macros').then(m => m.macros) };
		await macros.play();
		expect(get(logs).some(e => e.type === 'error' && e.message.includes('no events'))).toBe(true);
	});

	it('save returns false on failure', async () => {
		const { macros, logs } = await fresh(() => { throw new Error('disk full'); });
		await expect(macros.save('m.json')).resolves.toBe(false);
		expect(get(logs).some(e => e.type === 'error' && e.message.includes('disk full'))).toBe(true);
	});

	it('load returns false on failure', async () => {
		const { macros } = await fresh(() => { throw new Error('bad json'); });
		await expect(macros.load('m.json')).resolves.toBe(false);
	});

	it('clear writes an error log on failure', async () => {
		const { macros, logs } = await fresh(() => { throw new Error('denied'); });
		await macros.clear();
		expect(get(logs).some(e => e.type === 'error' && e.message.includes('denied'))).toBe(true);
	});

	it('refresh swallows exceptions without throwing', async () => {
		const { macros } = await fresh(() => { throw new Error('ipc down'); });
		await expect(macros.refresh()).resolves.toBeUndefined();
	});
});

describe('macro store: dev guard without invoke', () => {
	it('all operations are no-ops in dev mode', async () => {
		const macros = await devMode();
		await expect(macros.record()).resolves.toBeUndefined();
		await expect(macros.stop()).resolves.toBe(0);
		await expect(macros.play()).resolves.toBeUndefined();
		await expect(macros.save('a')).resolves.toBe(false);
		await expect(macros.load('a')).resolves.toBe(false);
		await expect(macros.clear()).resolves.toBeUndefined();
		await expect(macros.refresh()).resolves.toBeUndefined();
		expect(get(macros)).toEqual({ recording: false, paused: false, eventCount: 0 });
	});
});
