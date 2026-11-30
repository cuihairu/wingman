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

/**
 * Triggers page group 3: delay field write path, ColorPicker two-way binding write path, picker modal close path.
 * List / condition branches in triggers-page.test.ts, action type switching in triggers-page-2.test.ts.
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

async function openEditor(trigger: TriggerConfig) {
	triggers.set([trigger]);
	render(Page);
	await fireEvent.click(screen.getByText(trigger.name));
	await waitFor(() => {
		expect(screen.getByText(`编辑触发器: ${trigger.name}`)).toBeInTheDocument(); // i18n-keep: src-rendered title
	});
}

describe('triggers page: write path completion', () => {
	it('delay action duration input saved via parseInt0', async () => {
		await openEditor(makeTrigger());
		await fireEvent.click(screen.getByRole('button', { name: '+ 添加动作' })); // i18n-keep: src-rendered button
		const card = document.querySelector('.action-card')!;
		await fireEvent.change(card.querySelector('select')!, { target: { value: 'delay' } });
		// default 500 after switching, change to 750 then save
		const delayInput = card.querySelector('input[type="number"]') as HTMLInputElement;
		expect(delayInput).toHaveValue(500);
		await fireEvent.input(delayInput, { target: { value: '750' } });

		await fireEvent.click(screen.getByRole('button', { name: '保存', exact: true })); // i18n-keep: src-rendered button
		await waitFor(() => {
			expect(get(triggers)[0].actions[0]).toMatchObject({ type: 'delay', delay: 750 });
		});
	});

	it('ColorPicker color and tolerance write path saved onto the condition', async () => {
		await openEditor(makeTrigger({
			condition: { type: 'color_found', value: '#00ff00', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 20, interval: 1000 },
		}));

		// ColorPicker text input (placeholder #ff0000)
		const colorInput = screen.getByPlaceholderText('#ff0000') as HTMLInputElement;
		expect(colorInput.value).toBe('#00ff00');
		await fireEvent.input(colorInput, { target: { value: '#123456' } });

		// tolerance slider (input[type=range] inside ColorPicker)
		const range = document.querySelector('.color-picker input[type="range"]') as HTMLInputElement;
		await fireEvent.input(range, { target: { value: '42' } });

		await fireEvent.click(screen.getByRole('button', { name: '保存', exact: true })); // i18n-keep: src-rendered button
		await waitFor(() => {
			const saved = get(triggers)[0];
			expect(saved.condition.value).toBe('#123456');
			expect(saved.condition.tolerance).toBe(42);
		});
	});
});

describe('triggers page: picker modal close path', () => {
	it('pixel picker modal close button resets without backfilling', async () => {
		installCanvasStub();
		await openEditor(makeTrigger({
			// normalizeTrigger uses region coords as display value under pixel_changed
			condition: { type: 'pixel_changed', value: '', region: { x: 5, y: 5, width: 0, height: 0 }, tolerance: 10, interval: 1000 },
		}));

		await fireEvent.click(screen.getByTitle('从屏幕拾取像素坐标')); // i18n-keep: src-rendered title
		await screen.findByRole('dialog');
		await readyPickerModal();

		await fireEvent.click(screen.getByTitle('关闭 (Esc)')); // i18n-keep: src-rendered title
		await waitFor(() => {
			expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
		});
		// close does not backfill
		expect((screen.getByPlaceholderText('100,200') as HTMLInputElement).value).toBe('5,5');
	});

	it('click-coordinate picker modal cancel button resets', async () => {
		installCanvasStub();
		await openEditor(makeTrigger());
		await fireEvent.click(screen.getByRole('button', { name: '+ 添加动作' })); // i18n-keep: src-rendered button
		await fireEvent.change(document.querySelector('.action-card select')!, { target: { value: 'click' } });
		await fireEvent.click(screen.getByTitle('从屏幕拾取点击坐标')); // i18n-keep: src-rendered title
		await screen.findByRole('dialog');
		await readyPickerModal();

		await fireEvent.click(screen.getByRole('button', { name: '取消' })); // i18n-keep: src-rendered button
		await waitFor(() => {
			expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
		});
		// reopens fine afterwards (clickPickIndex reset)
		await fireEvent.click(screen.getByTitle('从屏幕拾取点击坐标')); // i18n-keep: src-rendered title
		await screen.findByRole('dialog');
	});
});
