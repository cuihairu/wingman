import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';

type TriggersModule = Awaited<typeof import('$lib/stores/triggers')>;
type TriggerConfig = TriggersModule['TriggerConfig'];

const INVOKE_KEY = '__TAURI_INVOKE__';

async function fresh(): Promise<TriggersModule> {
	vi.resetModules();
	return import('$lib/stores/triggers');
}

const baseCondition = { region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 10, interval: 1000 };

describe('triggers value conversion functions', () => {
	it('hexColorToRuntime: #rrggbb -> 0xRRGGBB, unrecognized input returned as-is', async () => {
		const { hexColorToRuntime } = await fresh();
		expect(hexColorToRuntime('#ff0000')).toBe('0xFF0000');
		expect(hexColorToRuntime('ff0000')).toBe('0xFF0000');
		expect(hexColorToRuntime('  #10FF00  '.trim())).toBe('0x10FF00');
		expect(hexColorToRuntime(' 0x10FF00 ')).toBe(' 0x10FF00 '); // whitespace/0x-prefixed values do not match, returned as-is
		expect(hexColorToRuntime('red')).toBe('red');
	});

	it('vkToHotkey: VK code -> key name, unknown code returned as-is', async () => {
		const { vkToHotkey } = await fresh();
		expect(vkToHotkey('120')).toBe('F9');
		expect(vkToHotkey('48')).toBe('0');
		expect(vkToHotkey('65')).toBe('A');
		expect(vkToHotkey('32')).toBe('SPACE');
		expect(vkToHotkey('13')).toBe('ENTER');
		expect(vkToHotkey('99999')).toBe('99999');
		expect(vkToHotkey('F9')).toBe('F9');
		expect(vkToHotkey('')).toBe('');
	});
});

describe('serializeForRuntime (GUI -> runtime IPC value format)', () => {
	it('returns as-is when there is no condition', async () => {
		const { serializeForRuntime } = await fresh();
		expect(serializeForRuntime({})).toEqual({});
	});

	it('color condition converts value; hotkey converts to VK code; pixel_changed writes value into region.x/y', async () => {
		const { serializeForRuntime } = await fresh();
		const color = serializeForRuntime({
			condition: { ...baseCondition, type: 'color_found', value: '#ff0000' },
		} as Partial<TriggerConfig>);
		expect(color.condition.value).toBe('0xFF0000');

		const hotkey = serializeForRuntime({
			condition: { ...baseCondition, type: 'hotkey_pressed', value: 'F9' },
		} as Partial<TriggerConfig>);
		expect(hotkey.condition.value).toBe('120');

		const pixel = serializeForRuntime({
			condition: { ...baseCondition, type: 'pixel_changed', value: '100, 200' },
		} as Partial<TriggerConfig>);
		expect(pixel.condition.value).toBe('100, 200');
		expect(pixel.condition.region).toMatchObject({ x: 100, y: 200 });
	});

	it('other types get no value conversion', async () => {
		const { serializeForRuntime } = await fresh();
		const out = serializeForRuntime({
			condition: { ...baseCondition, type: 'time_elapsed', value: '5000' },
		} as Partial<TriggerConfig>);
		expect(out.condition.value).toBe('5000');
	});
});

describe('normalizeTrigger (runtime -> GUI display format)', () => {
	it('normalizes aliases for every condition type, unknown falls back to color_found', async () => {
		const { triggers } = await fresh();
		triggers.set([
			{ id: '1', name: '', enabled: true, condition: { ...baseCondition, type: 'colorfound', value: '' }, actions: [] },
			{ id: '2', name: '', enabled: true, condition: { ...baseCondition, type: 'pixel', value: '' }, actions: [] },
			{ id: '3', name: '', enabled: true, condition: { ...baseCondition, type: 'ImageFound', value: '' }, actions: [] },
			{ id: '4', name: '', enabled: true, condition: { ...baseCondition, type: 'windowclosed', value: '' }, actions: [] },
			{ id: '5', name: '', enabled: true, condition: { ...baseCondition, type: 'process_started', value: '' }, actions: [] },
			{ id: '6', name: '', enabled: true, condition: { ...baseCondition, type: 'timeelapsed', value: '' }, actions: [] },
			{ id: '7', name: '', enabled: true, condition: { ...baseCondition, type: 'HotkeyPressed', value: '' }, actions: [] },
			{ id: '8', name: '', enabled: true, condition: { ...baseCondition, type: 'bogus', value: '' }, actions: [] },
		] as any);
		const types = get(triggers).map(t => t.condition.type);
		expect(types).toEqual([
			'color_found', 'color_found', 'image_found', 'window_closed',
			'process_started', 'time_elapsed', 'hotkey_pressed', 'color_found',
		]);
	});

	it('runtime values to GUI display: 0x colors, decimal colors, VK-code hotkeys, pixel_changed uses region coords', async () => {
		const { triggers } = await fresh();
		triggers.set([
			{ id: '1', name: '', enabled: true, condition: { ...baseCondition, type: 'color_found', value: '0xFF0000' }, actions: [] },
			{ id: '2', name: '', enabled: true, condition: { ...baseCondition, type: 'color_lost', value: '16711680' }, actions: [] },
			{ id: '3', name: '', enabled: true, condition: { ...baseCondition, type: 'color_lost', value: '0xABC' }, actions: [] },
			{ id: '4', name: '', enabled: true, condition: { ...baseCondition, type: 'hotkey_pressed', value: '120' }, actions: [] },
			{
				id: '5', name: '', enabled: true,
				condition: { ...baseCondition, type: 'pixel_changed', value: '', region: { x: 30, y: 40, width: 0, height: 0 } },
				actions: [],
			},
			{ id: '6', name: '', enabled: true, condition: { ...baseCondition, type: 'color_found', value: 'zzz' }, actions: [] },
			// 16777216 = 0x1000000 > 0xffffff: out-of-range decimal is not converted to hex, returned as-is
			{ id: '7', name: '', enabled: true, condition: { ...baseCondition, type: 'color_found', value: '16777216' }, actions: [] },
		] as any);
		const values = get(triggers).map(t => t.condition.value);
		expect(values).toEqual(['#ff0000', '#ff0000', '#000abc', 'F9', '30,40', 'zzz', '16777216']);
	});

	it('fills defaults for missing fields (id/name/enabled/region/tolerance/interval/oneShot/cooldown)', async () => {
		const { triggers } = await fresh();
		triggers.set([{}] as any);
		const t = get(triggers)[0];
		expect(t.id).toMatch(/^[0-9a-f-]{36}$/);
		expect(t.name).toBe('未命名触发器'); // i18n-keep: src default name
		expect(t.enabled).toBe(true);
		expect(t.condition.region).toEqual({ x: 0, y: 0, width: 0, height: 0 });
		expect(t.condition.tolerance).toBe(10);
		expect(t.condition.interval).toBe(1000);
		expect(t.oneShot).toBe(false);
		expect(t.cooldown).toBe(0);
		expect(t.last_triggered).toBe(false);
		expect(t.actions).toEqual([]);
	});

	it('one_shot/lastTriggered/lastTriggerTime underscore naming compatibility, trigger_type keeps the raw value', async () => {
		const { triggers } = await fresh();
		triggers.set([{
			id: 'x', name: 'n', enabled: true, type: 'time_elapsed',
			condition: { ...baseCondition, type: 'time_elapsed', value: '1' },
			actions: [{ type: 'KEYPRESS', value: 'F1' }, { type: 0 }, { type: 9 }, { type: 'weird' }],
			one_shot: true, cooldown: 5, lastTriggered: true, lastTriggerTime: 1234,
		}] as any);
		const t = get(triggers)[0];
		expect(t.trigger_type).toBe('time_elapsed');
		expect(t.oneShot).toBe(true);
		expect(t.cooldown).toBe(5);
		expect(t.last_triggered).toBe(true);
		expect(t.last_triggered_at).toBe(1234);
		expect(t.actions.map(a => a.type)).toEqual(['key_press', 'run_script', 'delay', 'log']);
	});

	it('action numeric enum mapping (runtime enum value -> GUI type)', async () => {
		const { triggers } = await fresh();
		triggers.set([{
			id: 'x', name: '', enabled: true,
			condition: { ...baseCondition, type: 'time_elapsed', value: '' },
			actions: [{ type: 1 }, { type: 2 }, { type: 3 }, { type: 4 }, { type: 5 }, { type: 6 }, { type: 7 }, { type: 8 }, {}],
		}] as any);
		expect(get(triggers)[0].actions.map(a => a.type)).toEqual([
			'click', 'key_press', 'type', 'stop_script', 'pause_script', 'show_message', 'play_audio', 'log', 'log',
		]);
	});

	it('action string alias normalization (runscript/macro/keypress/key/showmessage/playaudio)', async () => {
		const { triggers } = await fresh();
		triggers.set([{
			id: 'x', name: '', enabled: true,
			condition: { ...baseCondition, type: 'time_elapsed', value: '' },
			actions: [
				{ type: 'runscript' }, { type: 'macro' }, { type: 'stopscript' }, { type: 'pausescript' },
				{ type: 'click' }, { type: 'keypress' }, { type: 'key' }, { type: 'type' },
				{ type: 'showmessage' }, { type: 'playaudio' }, { type: 'delay' }, { type: 'log' },
			],
		}] as any);
		expect(get(triggers)[0].actions.map(a => a.type)).toEqual([
			'run_script', 'run_script', 'stop_script', 'pause_script',
			'click', 'key_press', 'key_press', 'type',
			'show_message', 'play_audio', 'delay', 'log',
		]);
	});
});

describe('triggers store (dev mode, no __TAURI_INVOKE__)', () => {
	beforeEach(() => {
		delete (window as any)[INVOKE_KEY];
	});

	it('add inserts and returns the id, using a timestamp when no id is given', async () => {
		const { triggers } = await fresh();
		const id = await triggers.add({ name: 'T1', enabled: true, condition: { ...baseCondition, type: 'color_found', value: '#00ff00' }, actions: [] });
		// do not call Date.now() again at assert time (millisecond jumps are flaky); only verify the id is a 13-digit millisecond timestamp
		expect(id).toMatch(/^\d{13}$/);
		expect(get(triggers)).toHaveLength(1);
		expect(get(triggers)[0].name).toBe('T1');
	});

	it('toggle returns the flipped enabled value', async () => {
		const { triggers } = await fresh();
		const id = await triggers.add({ name: 'T', enabled: false, condition: { ...baseCondition, type: 'color_found', value: '' }, actions: [] });
		await expect(triggers.toggle(id)).resolves.toBe(true);
		expect(get(triggers)[0].enabled).toBe(true);
		await expect(triggers.toggle(id)).resolves.toBe(false);
	});

	it('remove deletes the given item', async () => {
		const { triggers } = await fresh();
		const id = await triggers.add({ name: 'T', enabled: true, condition: { ...baseCondition, type: 'color_found', value: '' }, actions: [] });
		await triggers.remove(id);
		expect(get(triggers)).toHaveLength(0);
	});

	it('update merges fields', async () => {
		const { triggers } = await fresh();
		const id = await triggers.add({ name: 'T', enabled: true, condition: { ...baseCondition, type: 'color_found', value: '' }, actions: [] });
		await triggers.update(id, { name: 'T2' });
		expect(get(triggers)[0].name).toBe('T2');
	});

	it('markFired matches by id or name and records the timestamp', async () => {
		const { triggers } = await fresh();
		triggers.set([
			{ id: '1', name: 'pixel watch', enabled: true, condition: { ...baseCondition, type: 'color_found', value: '' }, actions: [] },
			{ id: '2', name: 'timer', enabled: true, condition: { ...baseCondition, type: 'time_elapsed', value: '' }, actions: [] },
		]);
		expect(triggers.markFired('1', undefined, 111)).toBe(true);
		expect(triggers.markFired(0, 'timer', 222)).toBe(true); // numeric id 0 + name match
		expect(triggers.markFired('ghost', 'nope', 333)).toBe(false);

		const items = get(triggers);
		expect(items[0]).toMatchObject({ last_triggered: true, last_triggered_at: 111 });
		expect(items[1]).toMatchObject({ last_triggered: true, last_triggered_at: 222 });

		// missing timestamp uses the current time
		const before = Date.now();
		triggers.markFired('1');
		expect(get(triggers)[0].last_triggered_at).toBeGreaterThanOrEqual(before);
	});

	it('loadDevData fills in the sample triggers', async () => {
		const { triggers } = await fresh();
		triggers.loadDevData();
		expect(get(triggers).map(t => t.name)).toEqual(['像素检测-HP药水', '定时器-每5秒']); // i18n-keep: src sample data
	});
});

describe('triggers store (invoke mode)', () => {
	let invokeMock: ReturnType<typeof vi.fn>;

	beforeEach(async () => {
		invokeMock = vi.fn();
		(window as any)[INVOKE_KEY] = invokeMock;
	});

	afterEach(() => {
		delete (window as any)[INVOKE_KEY];
	});

	it('load fetches and normalizes; failure is silent', async () => {
		const { triggers } = await fresh();
		invokeMock.mockResolvedValueOnce([{ id: '1', name: 'T', enabled: true, condition: { ...baseCondition, type: 'color_found', value: '0xff0000' }, actions: [] }]);
		await triggers.load();
		expect(invokeMock).toHaveBeenCalledWith('get_triggers');
		expect(get(triggers)[0].condition.value).toBe('#ff0000');

		invokeMock.mockRejectedValueOnce(new Error('down'));
		await expect(triggers.load()).resolves.toBeUndefined();
	});

	it('add serializes, dispatches and refreshes; failure returns an empty string', async () => {
		const { triggers } = await fresh();
		invokeMock.mockImplementation(async (cmd: string) => {
			if (cmd === 'add_trigger') return 'srv-1';
			if (cmd === 'get_triggers') return [{ id: 'srv-1', name: 'T', enabled: true, condition: { ...baseCondition, type: 'color_found', value: '' }, actions: [] }];
			return null;
		});
		const id = await triggers.add({ name: 'T', enabled: true, condition: { ...baseCondition, type: 'color_found', value: '#ff0000' }, actions: [] });
		expect(id).toBe('srv-1');
		expect(invokeMock).toHaveBeenCalledWith('add_trigger', {
			config: expect.objectContaining({ condition: expect.objectContaining({ value: '0xFF0000' }) }),
		});
		expect(get(triggers)).toHaveLength(1);

		invokeMock.mockRejectedValue(new Error('fail'));
		await expect(triggers.add({ name: 'X', enabled: true, condition: { ...baseCondition, type: 'color_found', value: '' }, actions: [] })).resolves.toBe('');
	});

	it('remove/update/toggle hit the backend and refresh', async () => {
		const { triggers } = await fresh();
		invokeMock.mockImplementation(async (cmd: string) => {
			if (cmd === 'get_triggers') {
				return [{ id: '1', name: 'T', enabled: true, condition: { ...baseCondition, type: 'color_found', value: '' }, actions: [] }];
			}
			if (cmd === 'toggle_trigger') return false;
			return null;
		});
		await triggers.load();

		await triggers.remove('1');
		expect(invokeMock).toHaveBeenCalledWith('remove_trigger', { id: '1' });

		await triggers.update('1', { name: 'T2' });
		expect(invokeMock).toHaveBeenCalledWith('update_trigger', { id: '1', config: expect.anything() });

		await expect(triggers.toggle('1')).resolves.toBe(false);
		expect(invokeMock).toHaveBeenCalledWith('toggle_trigger', { id: '1' });
	});

	it('toggle failure returns false; remove/update failures are silent', async () => {
		const { triggers } = await fresh();
		invokeMock.mockRejectedValue(new Error('down'));
		await expect(triggers.toggle('1')).resolves.toBe(false);
		await expect(triggers.remove('1')).resolves.toBeUndefined();
		await expect(triggers.update('1', {})).resolves.toBeUndefined();
	});
});
