import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { logs } from '$lib/stores/logs';
import { settings } from '$lib/stores/settings';
import { triggers, serializeForRuntime } from '$lib/stores/triggers';
import { scriptFiles } from '$lib/stores/script-files';

/**
 * Stores group 3: normalization boundaries and default fallbacks.
 * See triggers-store* for the main serializeForRuntime/normalizeTrigger paths, stores-misc-2 for timestamp boundaries.
 */

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
});

afterEach(() => {
	vi.restoreAllMocks();
});

describe('serializeForRuntime default-value write paths', () => {
	it('falls back to coordinate 0 when the pixel_changed value is invalid', () => {
		const out = serializeForRuntime({
			condition: { type: 'pixel_changed', value: '5,abc', region: { x: 0, y: 0, width: 3, height: 4 } } as any,
		});
		// y parses to NaN -> 0; the region spread keeps w/h
		expect(out.condition.region).toMatchObject({ x: 5, y: 0, width: 3, height: 4 });
	});

	it('uses all-zero coordinates when the pixel_changed value is an empty string', () => {
		const out = serializeForRuntime({
			condition: { type: 'pixel_changed', value: '', region: { x: 1, y: 2, width: 0, height: 0 } } as any,
		});
		expect(out.condition.region).toMatchObject({ x: 0, y: 0 });
	});

	it('passes an empty hotkey_pressed value through unchanged', () => {
		const out = serializeForRuntime({
			condition: { type: 'hotkey_pressed', value: '' } as any,
		});
		expect(out.condition.value).toBe('');
	});
});

describe('normalizeTrigger pixel display values', () => {
	it('displays 0 when region coordinates are missing (undefined)', () => {
		triggers.set([{
			condition: { type: 'pixel_changed', value: '', region: { y: 3, width: 1, height: 1 } as any },
		} as any]);
		expect(get(triggers)[0].condition.value).toBe('0,3');
	});

	it('keeps the supplied value when there is no region', () => {
		triggers.set([{
			condition: { type: 'pixel_changed', value: '9,9' } as any,
		} as any]);
		// region is undefined -> the displayValue branch keeps the original value
		expect(get(triggers)[0].condition.value).toBe('9,9');
	});
});

describe('triggers store: non-matching update and markFired paths', () => {
	it('leaves the list unchanged when the update target id does not exist', async () => {
		triggers.set([{ id: 'a', name: 'A', enabled: true, actions: [] } as any]);
		await triggers.update('missing', { name: 'X' } as any);
		expect(get(triggers)).toHaveLength(1);
		expect(get(triggers)[0].name).toBe('A');
	});

	it('uses the current time when markFired omits a timestamp', async () => {
		triggers.set([{ id: 'a', name: 'A', enabled: true, actions: [] } as any]);
		const before = Date.now();
		triggers.markFired('a');
		const entry = get(triggers)[0];
		expect(entry.last_triggered).toBe(true);
		expect(entry.last_triggered_at!).toBeGreaterThanOrEqual(before);
	});
});

describe('invalid settings.logLevel falls back to info', () => {
	it('filters logs at info when the level is invalid', () => {
		settings.update({ logLevel: 'garbage' as any });
		// debug is below info -> dropped; warning is above info -> kept
		logs.addRuntime('LowLevel', 'debug');
		logs.addRuntime('HighLevel', 'warning');
		const messages = get(logs).map(e => e.message);
		expect(messages).not.toContain('LowLevel');
		expect(messages).toContain('HighLevel');
		settings.update({ logLevel: 'info' });
	});
});

describe('script-files normalization defaults', () => {
	it('falls back to the path when a list_script_files entry has no name', async () => {
		vi.resetModules();
		(window as any).__TAURI_INVOKE__ = vi.fn(async (cmd: string) => {
			if (cmd === 'list_script_files') {
				return { entries: [{ path: 'x/y.lua', is_dir: false, size: 10, modified: 1 }], truncated: false };
			}
			if (cmd === 'get_scripts_root') return {};
			return {};
		});
		const sf = await import('$lib/stores/script-files');
		await sf.scriptFiles.load();
		let list: any[] = [];
		(sf.scriptFiles.subscribe as any).entries((s: any) => { list = s; })();
		expect(list[0].name).toBe('x/y.lua');
		delete (window as any).__TAURI_INVOKE__;
	});

	it('falls back to the default root when get_scripts_root returns nothing', async () => {
		vi.resetModules();
		(window as any).__TAURI_INVOKE__ = vi.fn(async (cmd: string) => {
			if (cmd === 'get_scripts_root') return {};
			if (cmd === 'list_script_files') return { entries: [], truncated: false };
			return {};
		});
		const sf = await import('$lib/stores/script-files');
		await sf.scriptFiles.loadRoot();
		let root: any = null;
		(sf.scriptFiles.subscribe as any).root((r: any) => { root = r; })();
		expect(root.root).toBe('');
		expect(root.source).toBe('default');
		delete (window as any).__TAURI_INVOKE__;
	});
});
