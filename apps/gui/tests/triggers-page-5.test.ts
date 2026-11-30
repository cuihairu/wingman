import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/triggers/+page.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';
import { triggers, type TriggerConfig } from '$lib/stores/triggers';

/** Triggers page group 5: last-fired title tooltip, title suffix after clearing the name, delay action 0 fallback. */

function makeTrigger(extra: Partial<TriggerConfig> = {}): TriggerConfig {
	return {
		id: 't1',
		name: 'heal',
		enabled: true,
		condition: { type: 'color_found', value: '#ff0000', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 10, interval: 1000 },
		actions: [],
		...extra,
	} as TriggerConfig;
}

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
	await connection.connect();
});

afterEach(() => {
	vi.restoreAllMocks();
});

describe('triggers page: last-fired tooltip', () => {
	it('dot lights up and shows last fired time when last_triggered_at is set', async () => {
		triggers.set([makeTrigger({ last_triggered: true, last_triggered_at: Date.now() } as Partial<TriggerConfig>)]);
		render(Page);
		const item = screen.getByText('heal').closest('.trigger-item') as HTMLElement;
		const dot = item.querySelector('.fired-dot') as HTMLElement;
		expect(dot.className).toContain('lit');
		expect(dot.getAttribute('title')).toContain('最近命中'); // i18n-keep: src-rendered prefix
	});

	it('invalid last_triggered_at shows as empty title fallback', async () => {
		triggers.set([makeTrigger({ last_triggered: true, last_triggered_at: Number.NaN } as Partial<TriggerConfig>)]);
		render(Page);
		const item = screen.getByText('heal').closest('.trigger-item') as HTMLElement;
		const dot = item.querySelector('.fired-dot') as HTMLElement;
		expect(dot.getAttribute('title')).toBe('尚未命中'); // i18n-keep: src-rendered label
	});
});

describe('triggers page: editor title', () => {
	it('title has no colon suffix after clearing the name', async () => {
		triggers.set([makeTrigger()]);
		render(Page);
		await fireEvent.click(screen.getByText('heal'));
		await waitFor(() => {
			expect(screen.getByText('编辑触发器: heal')).toBeInTheDocument(); // i18n-keep: src-rendered title
		});
		const nameInput = screen.getByLabelText('名称') as HTMLInputElement; // i18n-keep: src-rendered label
		await fireEvent.input(nameInput, { target: { value: '' } });
		await waitFor(() => {
			expect(screen.getByText('编辑触发器')).toBeInTheDocument(); // i18n-keep: src-rendered title
		});
	});
});

describe('triggers page: delay action', () => {
	it('delay input cleared shows 0 fallback', async () => {
		triggers.set([makeTrigger()]);
		render(Page);
		await fireEvent.click(screen.getByText('heal'));
		await fireEvent.click(screen.getByRole('button', { name: '+ 添加动作' })); // i18n-keep: src-rendered button
		await waitFor(() => {
			expect(screen.getByText('1')).toBeInTheDocument();
		});
		// default log action switched to delay
		const select = screen.getByDisplayValue('日志') as HTMLSelectElement; // i18n-keep: src-rendered label
		await fireEvent.change(select, { target: { value: 'delay' } });
		await waitFor(() => {
			expect(screen.getByText('延时 (ms)')).toBeInTheDocument(); // i18n-keep: src-rendered label
		});
		const delayInput = screen.getByLabelText('延时 (ms)') as HTMLInputElement; // i18n-keep: src-rendered label
		expect(delayInput.value).toBe('500');
		await fireEvent.input(delayInput, { target: { value: '' } });
		await waitFor(() => {
			expect((screen.getByLabelText('延时 (ms)') as HTMLInputElement).value).toBe('0'); // i18n-keep: src-rendered label
		});
	});
});
