import { describe, it, expect, beforeEach } from 'vitest';
import { get } from 'svelte/store';
import { logs } from '$lib/stores/logs';
import { settings } from '$lib/stores/settings';

describe('logs store', () => {
	beforeEach(() => {
		logs.clear();
		settings.update({ logLevel: 'info' });
	});

	it('add defaults to info level, gui source, [hh:mm:ss] time format', () => {
		logs.add('hello');
		const entries = get(logs);
		expect(entries).toHaveLength(1);
		expect(entries[0]).toMatchObject({ message: 'hello', type: 'info', source: 'gui' });
		expect(entries[0].time).toMatch(/^\[\d{2}:\d{2}:\d{2}\]$/);
	});

	it('add can specify a level', () => {
		logs.add('boom', 'error');
		expect(get(logs)[0].type).toBe('error');
	});

	it('addRuntime is filtered by settings.logLevel: debug is dropped at the entry under the info level', () => {
		logs.addRuntime('debug line', 'debug');
		expect(get(logs)).toHaveLength(0);

		logs.addRuntime('warn line', 'warning');
		expect(get(logs)).toHaveLength(1);
		expect(get(logs)[0]).toMatchObject({ message: 'warn line', type: 'warning', source: 'runtime' });
	});

	it('settings.logLevel=debug lets all levels through', () => {
		settings.update({ logLevel: 'debug' });
		logs.addRuntime('d', 'debug');
		logs.addRuntime('i', 'info');
		logs.addRuntime('e', 'error');
		expect(get(logs)).toHaveLength(3);
	});

	it('settings.logLevel=error lets only error through', () => {
		settings.update({ logLevel: 'error' });
		logs.addRuntime('w', 'warning');
		expect(get(logs)).toHaveLength(0);
		logs.addRuntime('e', 'error');
		expect(get(logs)).toHaveLength(1);
	});

	it('addRuntime prefers the event timestamp; falls back to now when missing or invalid', () => {
		const ts = new Date('2024-01-01T10:20:30').getTime();
		logs.addRuntime('with ts', 'info', ts);
		logs.addRuntime('bad ts', 'info', Number.NaN);
		logs.addRuntime('no ts', 'info');
		const entries = get(logs);
		const expected = `[${new Date(ts).toTimeString().split(' ')[0]}]`;
		expect(entries[0].time).toBe(expected);
		expect(entries[1].time).toMatch(/^\[\d{2}:\d{2}:\d{2}\]$/);
		expect(entries[2].time).toMatch(/^\[\d{2}:\d{2}:\d{2}\]$/);
	});

	it('notifyDropped only increases, non-numbers ignored', () => {
		logs.notifyDropped(5);
		expect(get(logs.dropped)).toBe(5);
		logs.notifyDropped(3);
		expect(get(logs.dropped)).toBe(5);
		logs.notifyDropped(Number.NaN);
		expect(get(logs.dropped)).toBe(5);
		logs.notifyDropped(9);
		expect(get(logs.dropped)).toBe(9);
	});

	it('trims the oldest logs beyond 1000 entries', () => {
		settings.update({ logLevel: 'debug' });
		for (let i = 0; i < 1002; i++) logs.addRuntime(`m${i}`, 'info');
		const entries = get(logs);
		expect(entries).toHaveLength(1000);
		expect(entries[0].message).toBe('m2');
		expect(entries[999].message).toBe('m1001');
	});

	it('clear empties both the list and the dropped count', () => {
		logs.notifyDropped(4);
		logs.add('x');
		logs.clear();
		expect(get(logs)).toHaveLength(0);
		expect(get(logs.dropped)).toBe(0);
	});
});
