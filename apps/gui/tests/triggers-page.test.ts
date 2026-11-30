import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import { get } from 'svelte/store';
import Page from '../src/routes/triggers/+page.svelte';
import { triggers, type TriggerConfig } from '$lib/stores/triggers';
import { logs } from '$lib/stores/logs';
import {
	installCanvasStub,
	installPointerCaptureStub,
	installTolerantStyleAttrStub,
	readyPickerModal,
	uninstallTolerantStyleAttrStub,
} from './helpers/test-utils';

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

describe('triggers page', () => {
	it('empty state render and add entry point', () => {
		render(Page);
		expect(screen.getByText('触发器')).toBeInTheDocument(); // i18n-keep: src-rendered title
		expect(screen.getByText('暂无触发器，点击"添加触发器"创建')).toBeInTheDocument(); // i18n-keep: src-rendered hint
		expect(screen.getByText('从左侧选择一个触发器进行编辑')).toBeInTheDocument(); // i18n-keep: src-rendered hint
	});

	it('add trigger: dev creates the default config and enters edit mode', async () => {
		render(Page);
		await fireEvent.click(screen.getByRole('button', { name: '添加触发器' })); // i18n-keep: src-rendered button
		expect(get(triggers)).toHaveLength(1);
		expect(get(triggers)[0].name).toBe('新建触发器'); // i18n-keep: src default name
		expect(screen.getByText('编辑触发器: 新建触发器')).toBeInTheDocument(); // i18n-keep: src-rendered title
		expect(screen.getByLabelText('名称')).toHaveValue('新建触发器'); // i18n-keep: src-rendered label/default name
		expect(get(logs).some(e => e.message === '已创建触发器')).toBe(true); // i18n-keep: src log message
	});

	it('list items render condition labels, fired marks and toggle buttons', async () => {
		triggers.set([
			makeTrigger({ id: 'a', name: 'enabled item', enabled: true, last_triggered: true, last_triggered_at: 1700000000000 }),
			makeTrigger({ id: 'b', name: 'disabled item', enabled: false, condition: { type: 'hotkey_pressed', value: 'F9', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 10, interval: 1000 } }),
		]);
		const { container } = render(Page);

		expect(screen.getByText('enabled item')).toBeInTheDocument();
		expect(screen.getByText('颜色找到')).toBeInTheDocument(); // i18n-keep: src-rendered label
		expect(screen.getByText('热键按下')).toBeInTheDocument(); // i18n-keep: src-rendered label

		const dots = container.querySelectorAll('.fired-dot');
		expect(dots[0]).toHaveClass('lit');
		expect(dots[0].getAttribute('title')).toBe(`最近命中 ${new Date(1700000000000).toTimeString().split(' ')[0]}`); // i18n-keep: src-rendered prefix
		expect(dots[1]).not.toHaveClass('lit');
		expect(dots[1].getAttribute('title')).toBe('尚未命中'); // i18n-keep: src-rendered label

		// toggle on/off
		const toggles = container.querySelectorAll('.toggle-btn');
		expect(toggles[0]).toHaveClass('enabled');
		expect(toggles[0].textContent).toBe('开'); // i18n-keep: src-rendered toggle text
		await fireEvent.click(toggles[0]);
		expect(get(triggers)[0].enabled).toBe(false);
	});

	it('selecting a trigger shows the edit panel; Enter/Space keys also select', async () => {
		triggers.set([makeTrigger()]);
		render(Page);
		const item = screen.getByText('heal trigger').closest('.trigger-item')!;

		await fireEvent.keyDown(item, { key: 'Enter' });
		expect(screen.getByText('编辑触发器: heal trigger')).toBeInTheDocument(); // i18n-keep: src-rendered title

		// Space selects too
		await fireEvent.click(screen.getByRole('button', { name: '添加触发器' })); // i18n-keep: src-rendered button; creates another item
		const items = document.querySelectorAll('.trigger-item');
		await fireEvent.keyDown(items[1], { key: ' ' });
		expect(document.querySelector('.trigger-item.active')).toBe(items[1]);
	});

	it('condition type branch UI: color/pixel/image/window/process/hotkey/timer', async () => {
		triggers.set([makeTrigger()]);
		render(Page);
		await fireEvent.click(screen.getByText('heal trigger'));

		const typeSelect = screen.getByLabelText('条件类型'); // i18n-keep: src-rendered label

		// color_found: ColorPicker + region + tolerance (the page's own "tolerance" plus ColorPicker's field-label)
		expect(screen.getByText('目标颜色（可从屏幕取色）')).toBeInTheDocument(); // i18n-keep: src-rendered label
		expect(screen.getByText('搜索区域（可在截图上框选）')).toBeInTheDocument(); // i18n-keep: src-rendered label
		expect(screen.getAllByText('容差').length).toBe(2); // i18n-keep: src-rendered label
		expect(screen.getByText('区域为 0 时搜索整个屏幕')).toBeInTheDocument(); // i18n-keep: src-rendered hint

		// pixel_changed: coordinate value + pick button + tolerance, no region
		await fireEvent.change(typeSelect, { target: { value: 'pixel_changed' } });
		expect(screen.getByText('监测像素坐标 (x,y)')).toBeInTheDocument(); // i18n-keep: src-rendered label
		expect(screen.getByTitle('从屏幕拾取像素坐标')).toBeInTheDocument(); // i18n-keep: src-rendered title
		expect(screen.queryByText('搜索区域（可在截图上框选）')).not.toBeInTheDocument(); // i18n-keep: src-rendered label
		expect(screen.getAllByText('容差').length).toBe(1); // i18n-keep: src-rendered label; no ColorPicker, only the condition panel's own

		// image_found: template path + region + tolerance
		await fireEvent.change(typeSelect, { target: { value: 'image_found' } });
		expect(screen.getByText('模板图片路径')).toBeInTheDocument(); // i18n-keep: src-rendered label
		expect(screen.getByText('搜索区域（可在截图上框选）')).toBeInTheDocument(); // i18n-keep: src-rendered label
		expect(screen.getAllByText('容差').length).toBe(1); // i18n-keep: src-rendered label
		expect(screen.queryByTitle('从屏幕拾取像素坐标')).not.toBeInTheDocument(); // i18n-keep: src-rendered title

		// window_closed: window title, no region no tolerance
		await fireEvent.change(typeSelect, { target: { value: 'window_closed' } });
		expect(screen.getByText('窗口标题（模糊匹配）')).toBeInTheDocument(); // i18n-keep: src-rendered label
		expect(screen.queryByText('搜索区域（可在截图上框选）')).not.toBeInTheDocument(); // i18n-keep: src-rendered label
		expect(screen.queryByText('容差')).not.toBeInTheDocument(); // i18n-keep: src-rendered label

		// process_started / hotkey_pressed / time_elapsed
		await fireEvent.change(typeSelect, { target: { value: 'process_started' } });
		expect(screen.getByText('进程名 (如 game.exe)')).toBeInTheDocument(); // i18n-keep: src-rendered label
		await fireEvent.change(typeSelect, { target: { value: 'hotkey_pressed' } });
		expect(screen.getByText('热键（单键，如 F9 / 1 / A）')).toBeInTheDocument(); // i18n-keep: src-rendered label
		await fireEvent.change(typeSelect, { target: { value: 'time_elapsed' } });
		expect(screen.queryByText('进程名 (如 game.exe)')).not.toBeInTheDocument(); // i18n-keep: src-rendered label
		// time_elapsed has no value input field (interval only)
		expect(screen.getByLabelText('检查间隔 (ms)')).toBeInTheDocument(); // i18n-keep: src-rendered label
	});

	it('action editing: add, type-switch fields, move-up/down and delete edges', async () => {
		triggers.set([makeTrigger()]);
		render(Page);
		await fireEvent.click(screen.getByText('heal trigger'));

		expect(screen.getByText('尚无动作，点击下方按钮添加')).toBeInTheDocument(); // i18n-keep: src-rendered hint
		await fireEvent.click(screen.getByRole('button', { name: '+ 添加动作' })); // i18n-keep: src-rendered button
		expect(screen.getByPlaceholderText('日志内容')).toBeInTheDocument(); // i18n-keep: src placeholder

		// switch to click: X/Y and coordinate picker
		const actionSelect = document.querySelector('.action-card select')!;
		await fireEvent.change(actionSelect, { target: { value: 'click' } });
		let card = document.querySelector('.action-card')!;
		expect(card.textContent).toContain('X');
		expect(card.textContent).toContain('Y');
		expect(screen.getByTitle('从屏幕拾取点击坐标')).toBeInTheDocument(); // i18n-keep: src-rendered title

		// type coordinates (scoped to the action card to avoid hitting the "check interval" number input)
		let actionNumbers = card.querySelectorAll('input[type="number"]');
		await fireEvent.input(actionNumbers[0], { target: { value: '35' } });
		expect(document.querySelectorAll('.action-card input[type="number"]')[0]).toHaveValue(35);

		// switch to delay: duration field
		await fireEvent.change(actionSelect, { target: { value: 'delay' } });
		expect(screen.getByText('延时 (ms)')).toBeInTheDocument(); // i18n-keep: src-rendered label

		// add another action to test ordering
		await fireEvent.click(screen.getByRole('button', { name: '+ 添加动作' })); // i18n-keep: src-rendered button
		let cards = document.querySelectorAll('.action-card');
		expect(cards).toHaveLength(2);

		// first card's move-up disabled, move-down enabled
		const up0 = cards[0].querySelector('.op-btn')!;
		expect(up0).toBeDisabled();
		await fireEvent.click(cards[0].querySelectorAll('.op-btn')[1]); // move down
		cards = document.querySelectorAll('.action-card');
		// the former first (delay) should now be second: the second card has the duration field
		expect(cards[1].textContent).toContain('延时 (ms)'); // i18n-keep: src-rendered label

		// delete one
		await fireEvent.click(cards[0].querySelector('.op-btn.danger')!);
		expect(document.querySelectorAll('.action-card')).toHaveLength(1);
	});

	it('save and delete (confirm and cancel paths)', async () => {
		triggers.set([makeTrigger()]);
		render(Page);
		await fireEvent.click(screen.getByText('heal trigger'));

		// save
		const nameInput = screen.getByLabelText('名称'); // i18n-keep: src-rendered label
		await fireEvent.input(nameInput, { target: { value: 'renamed trigger' } });
		await fireEvent.click(screen.getByRole('button', { name: '保存', exact: true })); // i18n-keep: src-rendered button
		expect(get(triggers)[0].name).toBe('renamed trigger');
		expect(get(logs).some(e => e.message === '已保存触发器: renamed trigger')).toBe(true); // i18n-keep: src log message

		// delete cancel
		const confirmSpy = vi.spyOn(window, 'confirm').mockReturnValue(false);
		await fireEvent.click(screen.getByRole('button', { name: '删除' })); // i18n-keep: src-rendered button
		expect(confirmSpy).toHaveBeenCalledWith(expect.stringContaining('renamed trigger'));
		expect(get(triggers)).toHaveLength(1);

		// delete confirm
		confirmSpy.mockReturnValue(true);
		await fireEvent.click(screen.getByRole('button', { name: '删除' })); // i18n-keep: src-rendered button
		expect(get(triggers)).toHaveLength(0);
		expect(get(logs).some(e => e.message === '已删除触发器')).toBe(true); // i18n-keep: src log message
		expect(screen.getByText('从左侧选择一个触发器进行编辑')).toBeInTheDocument(); // i18n-keep: src-rendered hint
	});

	it('pixel_changed pick button opens the picker modal and backfills coordinates', async () => {
		installCanvasStub();
		triggers.set([makeTrigger({ condition: { type: 'pixel_changed', value: '', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 10, interval: 1000 } })]);
		render(Page);
		await fireEvent.click(screen.getByText('heal trigger'));

		await fireEvent.click(screen.getByTitle('从屏幕拾取像素坐标')); // i18n-keep: src-rendered title
		expect(await screen.findByRole('dialog')).toBeInTheDocument();
		await readyPickerModal();

		const surface = screen.getByRole('img', { name: '屏幕截图，点击拾取颜色' }); // i18n-keep: src-rendered aria-label
		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.click(await screen.findByRole('button', { name: '确定' })); // i18n-keep: src-rendered button

		// value backfilled with absolute screen coordinates
		expect((screen.getByPlaceholderText('100,200') as HTMLInputElement).value).toBe('128,72');
		expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
	});

	it('click action coordinate picker modal backfills X/Y', async () => {
		installCanvasStub();
		triggers.set([makeTrigger()]);
		render(Page);
		await fireEvent.click(screen.getByText('heal trigger'));

		await fireEvent.click(screen.getByRole('button', { name: '+ 添加动作' })); // i18n-keep: src-rendered button
		await fireEvent.change(document.querySelector('.action-card select')!, { target: { value: 'click' } });
		await fireEvent.click(screen.getByTitle('从屏幕拾取点击坐标')); // i18n-keep: src-rendered title

		await readyPickerModal();
		const surface = screen.getByRole('img', { name: '屏幕截图，点击拾取颜色' }); // i18n-keep: src-rendered aria-label
		await fireEvent.pointerDown(surface, { clientX: 5, clientY: 2.5, pointerId: 1 });
		await fireEvent.click(await screen.findByRole('button', { name: '确定' })); // i18n-keep: src-rendered button

		const actionNumbers = document.querySelectorAll('.action-card input[type="number"]');
		expect(actionNumbers[0]).toHaveValue(50);
		expect(actionNumbers[1]).toHaveValue(25);
		expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
	});

	it('advanced options: fire once and cooldown', async () => {
		triggers.set([makeTrigger({ oneShot: true, cooldown: 500 })]);
		render(Page);
		await fireEvent.click(screen.getByText('heal trigger'));

		const oneShot = screen.getByRole('checkbox', { name: '仅触发一次' }); // i18n-keep: src-rendered label
		expect(oneShot).toBeChecked();
		expect(screen.getByLabelText('冷却时间 (ms)')).toHaveValue(500); // i18n-keep: src-rendered label
	});
});
