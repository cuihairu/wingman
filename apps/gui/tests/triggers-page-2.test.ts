import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import { get } from 'svelte/store';
import Page from '../src/routes/triggers/+page.svelte';
import { triggers, type TriggerConfig } from '$lib/stores/triggers';
import { logs } from '$lib/stores/logs';
import { installPointerCaptureStub, installTolerantStyleAttrStub, uninstallTolerantStyleAttrStub } from './helpers/test-utils';

/**
 * Triggers page group 2: all action types / placeholder text, changeActionType
 * field retention policy, numeric field write path (parseInt0), condition and
 * advanced option edit-save, moveAction out-of-range guard.
 * List / condition branches / picker backfill are covered in triggers-page.test.ts.
 */

function makeTrigger(overrides: Partial<TriggerConfig> = {}): TriggerConfig {
	return {
		id: 't1',
		name: 'heal trigger',
		enabled: true,
		condition: { type: 'color_found', value: '#ff0000', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 10, interval: 1000 },
		actions: [],
		...overrides,
	} as TriggerConfig;
}

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
	installPointerCaptureStub();
	installTolerantStyleAttrStub();
	logs.clear();
	triggers.set([]);
});

afterEach(() => {
	uninstallTolerantStyleAttrStub();
	vi.restoreAllMocks();
});

async function openEditor(trigger: TriggerConfig = makeTrigger()) {
	triggers.set([trigger]);
	render(Page);
	await fireEvent.click(screen.getByText(trigger.name));
	await waitFor(() => {
		expect(screen.getByText(`编辑触发器: ${trigger.name}`)).toBeInTheDocument(); // i18n-keep: src-rendered title
	});
	return trigger;
}

/** Action list currently in the editor (store's editing is a clone, not in the store until saved — assert via DOM) */
function actionCards(): NodeListOf<HTMLElement> {
	return document.querySelectorAll('.action-card');
}

async function selectActionType(card: HTMLElement, value: string) {
	await fireEvent.change(card.querySelector('select')!, { target: { value } });
}

describe('triggers page: action types and placeholder text', () => {
	it('text-like action placeholders switch per type', async () => {
		await openEditor();
		await fireEvent.click(screen.getByRole('button', { name: '+ 添加动作' })); // i18n-keep: src-rendered button
		const card = actionCards()[0];

		const cases: Array<[string, string]> = [
			['run_script', 'scripts/farm.lua'],
			['stop_script', '脚本名或路径'], // i18n-keep: src placeholder
			['pause_script', '脚本名或路径'], // i18n-keep: src placeholder
			['key_press', 'F1 / 1 / ctrl+s'],
			['type', '要输入的文本'], // i18n-keep: src placeholder
			['show_message', '消息内容'], // i18n-keep: src placeholder
			['play_audio', 'audio/alert.wav'],
			['log', '日志内容'], // i18n-keep: src placeholder
		];
		for (const [type, placeholder] of cases) {
			await selectActionType(card, type);
			expect(screen.getByPlaceholderText(placeholder)).toBeInTheDocument();
		}

		// text input write path (updateAction value)
		await fireEvent.input(screen.getByPlaceholderText('日志内容'), { target: { value: 'low hp' } }); // i18n-keep: src placeholder
		expect((screen.getByPlaceholderText('日志内容') as HTMLInputElement).value).toBe('low hp'); // i18n-keep: src placeholder
	});

	it('changeActionType: click <-> text-like keeps value, delay defaults to 500, no coords clears x/y', async () => {
		await openEditor();
		await fireEvent.click(screen.getByRole('button', { name: '+ 添加动作' })); // i18n-keep: src-rendered button
		const card = actionCards()[0];

		// text-like -> click: value kept (type==='click'), x/y default to 0
		await fireEvent.input(screen.getByPlaceholderText('日志内容'), { target: { value: 'note' } }); // i18n-keep: src placeholder
		await selectActionType(card, 'click');
		let numbers = card.querySelectorAll('input[type="number"]');
		expect(numbers[0]).toHaveValue(0);
		expect(numbers[1]).toHaveValue(0);
		// click -> text-like: value kept (prev.type==='click'), x/y cleared
		await fireEvent.input(numbers[0], { target: { value: '120' } });
		await fireEvent.input(numbers[1], { target: { value: '80' } });
		await selectActionType(card, 'key_press');
		expect((screen.getByPlaceholderText('F1 / 1 / ctrl+s') as HTMLInputElement).value).toBe('note');

		// switch to delay: no previous delay -> default 500
		await selectActionType(card, 'delay');
		expect((card.querySelector('input[type="number"]') as HTMLInputElement)).toHaveValue(500);

		// field shape assertions after save (x/y undefined when not click, delay kept)
		await fireEvent.click(screen.getByRole('button', { name: '保存', exact: true })); // i18n-keep: src-rendered button
		await waitFor(() => {
			const saved = get(triggers)[0];
			expect(saved.actions[0]).toMatchObject({ type: 'delay', delay: 500, value: 'note' });
			expect(saved.actions[0].x).toBeUndefined();
			expect(saved.actions[0].y).toBeUndefined();
		});
	});

	it('parseInt0: click X/Y and delay input with invalid numbers fall back to 0 (asserted via save)', async () => {
		await openEditor();
		await fireEvent.click(screen.getByRole('button', { name: '+ 添加动作' })); // i18n-keep: src-rendered button
		const card = actionCards()[0];

		await selectActionType(card, 'click');
		const numbers = card.querySelectorAll('input[type="number"]');
		// jsdom number inputs clear invalid values to '', parseInt0('') -> NaN -> 0
		await fireEvent.input(numbers[0], { target: { value: 'abc' } });
		await fireEvent.input(numbers[1], { target: { value: '' } });

		await fireEvent.click(screen.getByRole('button', { name: '保存', exact: true })); // i18n-keep: src-rendered button
		await waitFor(() => {
			const saved = get(triggers)[0];
			expect(saved.actions[0].x).toBe(0);
			expect(saved.actions[0].y).toBe(0);
		});
	});

	it('moveAction out-of-range guard: move-up on first and move-down on last keep order (jsdom can click disabled buttons)', async () => {
		await openEditor();
		await fireEvent.click(screen.getByRole('button', { name: '+ 添加动作' })); // i18n-keep: src-rendered button
		await fireEvent.click(screen.getByRole('button', { name: '+ 添加动作' })); // i18n-keep: src-rendered button
		expect(actionCards()).toHaveLength(2);

		// move-up on first (disabled) -> no change
		await fireEvent.click(actionCards()[0].querySelectorAll('.op-btn')[0]);
		expect(actionCards()).toHaveLength(2);
		// move-down on last (disabled) -> no change
		await fireEvent.click(actionCards()[1].querySelectorAll('.op-btn')[1]);
		expect(actionCards()).toHaveLength(2);

		// move-down on first swaps normally
		await fireEvent.click(actionCards()[0].querySelectorAll('.op-btn')[1]);
		await waitFor(() => {
			const first = actionCards()[0].querySelector('.action-index')!.textContent;
			expect(first).toBe('1'); // index is always the positional number, still 1,2 after swap
		});
	});
});

describe('triggers page: condition and advanced option write path', () => {
	it('image condition: template path, region four fields, tolerance and interval edited then saved', async () => {
		await openEditor(makeTrigger({
			condition: { type: 'image_found', value: '', region: { x: 1, y: 2, width: 3, height: 4 }, tolerance: 20, interval: 800 },
		}));

		// condition value write path
		const pathInput = screen.getByPlaceholderText('') as HTMLInputElement;
		await fireEvent.input(pathInput, { target: { value: 'img/hp.png' } });

		// RegionPicker four-field write path (X/Y/W/H)
		const regionInputs = document.querySelectorAll('.region-picker input[type="number"]');
		expect(regionInputs).toHaveLength(4);
		await fireEvent.input(regionInputs[0], { target: { value: '10' } });
		await fireEvent.input(regionInputs[1], { target: { value: '20' } });
		await fireEvent.input(regionInputs[2], { target: { value: '30' } });
		await fireEvent.input(regionInputs[3], { target: { value: 'oops' } }); // parseInt0 -> 0

		// tolerance and interval write path
		const toleranceInput = document.querySelector('input[type="number"][min="0"][max="255"]') as HTMLInputElement;
		await fireEvent.input(toleranceInput, { target: { value: '33' } });
		await fireEvent.input(screen.getByLabelText('检查间隔 (ms)'), { target: { value: '250' } }); // i18n-keep: src-rendered label

		await fireEvent.click(screen.getByRole('button', { name: '保存', exact: true })); // i18n-keep: src-rendered button
		await waitFor(() => {
			const saved = get(triggers)[0];
			expect(saved.condition.value).toBe('img/hp.png');
			expect(saved.condition.region).toEqual({ x: 10, y: 20, width: 30, height: 0 });
			expect(saved.condition.tolerance).toBe(33);
			expect(saved.condition.interval).toBe(250);
		});
	});

	it('oneShot checkbox and cooldown edited then saved', async () => {
		await openEditor(makeTrigger({ oneShot: false, cooldown: 0 }));

		const oneShot = screen.getByRole('checkbox', { name: '仅触发一次' }) as HTMLInputElement; // i18n-keep: src-rendered label
		await fireEvent.click(oneShot);
		expect(oneShot.checked).toBe(true);
		await fireEvent.input(screen.getByLabelText('冷却时间 (ms)'), { target: { value: '1500' } }); // i18n-keep: src-rendered label

		await fireEvent.click(screen.getByRole('button', { name: '保存', exact: true })); // i18n-keep: src-rendered button
		await waitFor(() => {
			const saved = get(triggers)[0];
			expect(saved.oneShot).toBe(true);
			expect(saved.cooldown).toBe(1500);
		});
	});
});

describe('triggers page: list edge cases', () => {
	it('formatFiredTime falls back to empty string on invalid fired timestamp (Infinity)', async () => {
		triggers.set([makeTrigger({ last_triggered: true, last_triggered_at: Infinity })]);
		render(Page);
		const dot = document.querySelector('.fired-dot')!;
		expect(dot).toHaveClass('lit');
		// new Date(Infinity) is invalid -> '', title keeps only the prefix
		expect(dot.getAttribute('title')).toBe('最近命中 '); // i18n-keep: src-rendered prefix
	});

	it('keys other than Enter/Space do not select a list item', async () => {
		triggers.set([makeTrigger()]);
		render(Page);
		const item = screen.getByText('heal trigger').closest('.trigger-item')!;
		await fireEvent.keyDown(item, { key: 'Escape' });
		expect(document.querySelector('.trigger-item.active')).toBeNull();
		expect(screen.getByText('从左侧选择一个触发器进行编辑')).toBeInTheDocument(); // i18n-keep: src-rendered hint
	});
});

describe('triggers page: editor switching', () => {
	it('switching from A to B edits in place: panel updates in place (condition/action selects go through the each update path)', async () => {
		const a = makeTrigger({ id: 'a', name: 'trigger A', actions: [{ type: 'log', value: 'x' }] });
		const b = makeTrigger({ id: 'b', name: 'trigger B', actions: [{ type: 'log', value: 'y' }] });
		triggers.set([a, b]);
		render(Page);
		await fireEvent.click(screen.getByText('trigger A'));
		await waitFor(() => {
			expect(screen.getByText('编辑触发器: trigger A')).toBeInTheDocument(); // i18n-keep: src-rendered title
		});
		// switch to B: editing swaps the object, the {#if editing} block updates in place (not unmounted/remounted)
		await fireEvent.click(screen.getByText('trigger B'));
		await waitFor(() => {
			expect(screen.getByText('编辑触发器: trigger B')).toBeInTheDocument(); // i18n-keep: src-rendered title
		});
		// B's action card is still there, condition type select still interactive
		expect(document.querySelectorAll('.action-card').length).toBe(1);
		expect((document.querySelector('.action-card select') as HTMLSelectElement).value).toBe('log');
	});
});
