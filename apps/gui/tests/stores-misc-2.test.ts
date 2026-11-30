import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { logs } from '$lib/stores/logs';
import { scriptFiles, type ScriptFileEntry } from '$lib/stores/script-files';

/** Stores group 2: log timestamp boundaries, script-files dev write path, connection non-Error message */

const TIME_RE = /^\[\d{2}:\d{2}:\d{2}\]$/;

/// scriptFiles is a composite store (subscribe.entries and other slices), so read a manual snapshot
function entriesOf(): ScriptFileEntry[] {
	let list: ScriptFileEntry[] = [];
	const unsub = (scriptFiles.subscribe as any).entries((state: ScriptFileEntry[]) => {
		list = state;
	});
	unsub();
	return list;
}

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
});

afterEach(() => {
	vi.restoreAllMocks();
});

describe('logs.addRuntime timestamp boundaries', () => {
	it('uses the current time when ts is omitted', () => {
		logs.addRuntime('rt-event');
		const entries = get(logs);
		expect(entries).toHaveLength(1);
		expect(entries[0].source).toBe('runtime');
		expect(entries[0].time).toMatch(TIME_RE);
	});

	it('falls back to the current time when ts is Infinity (invalid Date)', () => {
		logs.addRuntime('InvalidTimestamp', 'info', Infinity);
		const entry = get(logs).at(-1)!;
		expect(entry.message).toBe('InvalidTimestamp');
		expect(entry.time).toMatch(TIME_RE);
	});

	it('formats a valid ts as the time of that instant', () => {
		// Fixed instant 12:34:56 (local time zone)
		const fixed = new Date(2026, 0, 1, 12, 34, 56).getTime();
		logs.addRuntime('FixedTimestamp', 'info', fixed);
		expect(get(logs).at(-1)!.time).toBe('[12:34:56]');
	});
});

describe('script-files dev write path', () => {
	it('adds no duplicate entry when create targets an existing path', async () => {
		await scriptFiles.load();
		const before = entriesOf();
		expect(before.length).toBeGreaterThan(0);

		await scriptFiles.create('scripts/example.lua');
		const after = entriesOf();
		expect(after).toHaveLength(before.length);
		expect(after.filter(e => e.path === 'scripts/example.lua')).toHaveLength(1);
	});

	it('appends an entry to the dev list when writing a new path', async () => {
		await scriptFiles.load();
		const before = entriesOf();

		await scriptFiles.write('scripts/added.lua', 'print(1)');
		const after = entriesOf();
		expect(after).toHaveLength(before.length + 1);
		expect(after.some(e => e.path === 'scripts/added.lua' && !e.is_dir)).toBe(true);
	});
});

describe('connection error message from a non-Error object (invoke mode)', () => {
	it('shows the string form in the error panel when connect_ipc throws a string', async () => {
		vi.resetModules();
		(window as any).__TAURI_INVOKE__ = vi.fn((cmd: string) => {
			if (cmd === 'connect_ipc') throw 'dial unix: raw failure';
			return {};
		});
		const { connection } = await import('$lib/stores/connection');
		await expect(connection.connect()).rejects.toBe('dial unix: raw failure');

		const state = get(connection);
		expect(state.ipc.state).toBe('error');
		expect(state.ipc.message).toBe('dial unix: raw failure');
		expect(state.connected).toBe(false);
		delete (window as any).__TAURI_INVOKE__;
	});
});
