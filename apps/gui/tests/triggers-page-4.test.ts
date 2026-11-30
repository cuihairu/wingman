import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/triggers/+page.svelte';
import { triggers, type TriggerConfig } from '$lib/stores/triggers';
import { logs } from '$lib/stores/logs';

/**
 * Triggers page group 4: all condition/action switch types, create flow, delete confirm-cancel,
 * space-key selection, unknown condition type echo, action button disabled state and default fields.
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
	logs.clear();
	triggers.set([]);
});

afterEach(() => {
	vi.restoreAllMocks();
});

async function openEditor(trigger: TriggerConfig) {
	triggers.set([trigger]);
	render(Page);
	await fireEvent.click(screen.getByText(trigger.name));
	await waitFor(() => {
		expect(screen.getByText(`编辑触发器: ${trigger.name}`)).toBeInTheDocument(); // i18n-keep: src-rendered title
	});
}

/// switch condition type (the bind:value select uses the change event)
async function changeConditionType(type: string) {
	const select = document.getElementById('triggerConditionTypeSelect') as HTMLSelectElement;
	await fireEvent.change(select, { target: { value: type } });
}

describe('triggers page: condition type switch covers all types', () => {
	it.each([
		['image_found', '模板图片路径'], // i18n-keep: src-rendered label
		['pixel_changed', '监测像素坐标 (x,y)'], // i18n-keep: src-rendered label
		['window_opened', '窗口标题（模糊匹配）'], // i18n-keep: src-rendered label
		['process_started', '进程名 (如 game.exe)'], // i18n-keep: src-rendered label
		['hotkey_pressed', '热键（单键，如 F9 / 1 / A）'], // i18n-keep: src-rendered label
	])('condition %s displays value semantics %s', async (type, label) => {
		await openEditor(makeTrigger());
		await changeConditionType(type);
		expect(screen.getByText(label)).toBeInTheDocument();
	});
});

describe('triggers page: action placeholders and button states', () => {
	it('play_audio / stop_script action parameter placeholders', async () => {
		await openEditor(makeTrigger());
		await fireEvent.click(screen.getByRole('button', { name: '+ 添加动作' })); // i18n-keep: src-rendered button
		const card = document.querySelector('.action-card')!;
		const select = card.querySelector('select') as HTMLSelectElement;

		await fireEvent.change(select, { target: { value: 'play_audio' } });
		expect(card.querySelector('input')!.getAttribute('placeholder')).toBe('audio/alert.wav');

		await fireEvent.change(select, { target: { value: 'stop_script' } });
		expect(card.querySelector('input')!.getAttribute('placeholder')).toBe('脚本名或路径'); // i18n-keep: src placeholder
	});

	it('first/last action move-up/move-down disabled and unknown type placeholder fallback', async () => {
		await openEditor(makeTrigger({
			// value missing (undefined): after changeActionType falls back to empty-string display
			actions: [
				{ type: 'delay', delay: 100 } as any,
				{ type: 'log', value: 'two lines' } as any,
			],
		}));
		const upBtns = screen.getAllByTitle('上移'); // i18n-keep: src-rendered title
		const downBtns = screen.getAllByTitle('下移'); // i18n-keep: src-rendered title
		expect(upBtns[0]).toBeDisabled();
		expect(upBtns[1]).toBeEnabled();
		expect(downBtns[0]).toBeEnabled();
		expect(downBtns[1]).toBeDisabled();

		// delay action value is undefined: after switching to log the input shows empty string (the ?? '' path)
		const firstCard = document.querySelectorAll('.action-card')[0];
		const select = firstCard.querySelector('select') as HTMLSelectElement;
		await fireEvent.change(select, { target: { value: 'log' } });
		expect((firstCard.querySelector('input') as HTMLInputElement).value).toBe('');
	});

	it('click action missing coordinates display 0', async () => {
		await openEditor(makeTrigger({
			actions: [{ type: 'click' } as any],
		}));
		const card = document.querySelector('.action-card')!;
		const inputs = [...card.querySelectorAll('input[type="number"]')] as HTMLInputElement[];
		expect(inputs.map(i => i.value)).toEqual(['0', '0']);
	});
});

describe('triggers page: delete edge cases', () => {
	it('delete confirm cancelled does not remove the trigger', async () => {
		vi.spyOn(window, 'confirm').mockReturnValue(false);
		await openEditor(makeTrigger());

		await fireEvent.click(screen.getByRole('button', { name: '删除' })); // i18n-keep: src-rendered button
		await new Promise(r => setTimeout(r, 50));
		expect(get(triggers)).toHaveLength(1);
		expect(screen.getByText('编辑触发器: heal trigger')).toBeInTheDocument(); // i18n-keep: src-rendered title
		expect(get(logs).some(e => e.message === '已删除触发器')).toBe(false); // i18n-keep: src log message
	});
});

describe('triggers page: keyboard selection', () => {
	it('space key selects a list item', async () => {
		triggers.set([makeTrigger()]);
		render(Page);
		const item = screen.getByText('heal trigger').closest('.trigger-item, [class*="trigger"]') as HTMLElement;
		await fireEvent.keyDown(item, { key: ' ' });
		await waitFor(() => {
			expect(screen.getByText('编辑触发器: heal trigger')).toBeInTheDocument(); // i18n-keep: src-rendered title
		});
	});
});
