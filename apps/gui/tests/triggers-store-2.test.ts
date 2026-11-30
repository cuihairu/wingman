import { describe, it, expect, beforeEach } from 'vitest';
import { get } from 'svelte/store';
import { triggers, serializeForRuntime, type TriggerConfig } from '$lib/stores/triggers';

/** Triggers store group 2: condition type alias normalization completion and hotkeyToVk edges (see triggers-store.test.ts) */

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
	triggers.set([]);
});

describe('triggers store: condition type alias normalization (completion)', () => {
	it('compact aliases for image_lost / window_opened / process_stopped', () => {
		const mk = (type: string): Partial<TriggerConfig> => ({
			name: 'alias item',
			condition: { type, value: 'x', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 0, interval: 0 } as any,
		});
		triggers.set([
			{ id: '1', enabled: true, ...mk('imagelost') } as TriggerConfig,
			{ id: '2', enabled: true, ...mk('windowopened') } as TriggerConfig,
			{ id: '3', enabled: true, ...mk('processstopped') } as TriggerConfig,
		]);
		const items = get(triggers);
		expect(items.map(t => t.condition.type)).toEqual(['image_lost', 'window_opened', 'process_stopped']);
	});
});

describe('serializeForRuntime: hotkey edges', () => {
	it('pure numeric VK code passed through as-is', () => {
		const out = serializeForRuntime({
			condition: { type: 'hotkey_pressed', value: '120', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 0, interval: 0 } as any,
		});
		expect(out.condition.value).toBe('120');
	});

	it('unrecognized key combo returned as-is', () => {
		const out = serializeForRuntime({
			condition: { type: 'hotkey_pressed', value: 'ctrl+s', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 0, interval: 0 } as any,
		});
		expect(out.condition.value).toBe('ctrl+s');
	});

	it('key name converted to a decimal VK-code string', () => {
		const out = serializeForRuntime({
			condition: { type: 'hotkey_pressed', value: 'F9', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 0, interval: 0 } as any,
		});
		expect(out.condition.value).toBe('120'); // 0x78
	});

	it('pixel_changed value written into region.x/y', () => {
		const out = serializeForRuntime({
			condition: { type: 'pixel_changed', value: '30,40', region: { x: 0, y: 0, width: 100, height: 50 } } as any,
		});
		expect(out.condition.region).toMatchObject({ x: 30, y: 40, width: 100, height: 50 });
	});

	it('no condition returns as-is', () => {
		expect(serializeForRuntime({ id: 'x', name: 'n' })).toEqual({ id: 'x', name: 'n' });
	});
});
