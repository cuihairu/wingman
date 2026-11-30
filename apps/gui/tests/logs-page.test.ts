import { describe, it, expect, vi, beforeEach } from 'vitest';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import { get } from 'svelte/store';
import Page from '../src/routes/logs/+page.svelte';
import { logs, type LogEntry } from '$lib/stores/logs';
import { installClipboardStub, installObjectURLStub } from './helpers/test-utils';

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
});

/// Read the numbers on the four metric cards
function cardValues(container: HTMLElement): string[] {
	return [...container.querySelectorAll('.metric-card strong')].map(el => el.textContent ?? '');
}

describe('Logs page', () => {
	it('empty state renders with disabled export/clear buttons', () => {
		const { container } = render(Page);
		expect(screen.getByText('系统日志')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('还没有日志')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByRole('button', { name: '导出' })).toBeDisabled(); // i18n-keep
		expect(screen.getByRole('button', { name: '清空' })).toBeDisabled(); // i18n-keep
		expect(cardValues(container)).toEqual(['0', '0', '0', '0']);
	});

	it('entries render time, level badge and source abbreviation', () => {
		logs.add('GUI action', 'info');
		logs.addRuntime('runtime report', 'warning');
		const { container } = render(Page);
		expect(screen.getByText('GUI action')).toBeInTheDocument();
		expect(screen.getByText('runtime report')).toBeInTheDocument();
		expect(container.querySelector('.log-level.log-info')!.textContent).toBe('INFO');
		expect(container.querySelector('.log-level.log-warning')!.textContent).toBe('WARNING');
		expect(container.querySelector('.src-gui')).toBeInTheDocument();
		expect(container.querySelector('.src-runtime')!.textContent).toBe('RT');
		expect(screen.getByText('2 lines')).toBeInTheDocument();
	});

	it('metric cards count total/source/warnings/errors', () => {
		logs.add('a', 'info');
		logs.add('b', 'error');
		logs.add('c', 'error');
		logs.add('d', 'warning');
		logs.addRuntime('e', 'info');
		const { container } = render(Page);
		expect(cardValues(container)).toEqual(['5', '1', '1', '2']);
	});

	it('level filter combined with source filter', async () => {
		logs.add('info line', 'info');
		logs.add('error line', 'error');
		logs.addRuntime('runtime line', 'info');
		const { container } = render(Page);

		// level group: errors
		await fireEvent.click(screen.getByRole('button', { name: '错误' })); // i18n-keep
		expect(screen.getByText('error line')).toBeInTheDocument();
		expect(screen.queryByText('info line')).not.toBeInTheDocument();
		expect(screen.getByText('1 lines')).toBeInTheDocument();

		// stack the source group: GUI → "error line" still has gui source, kept
		const sourceGroup = container.querySelectorAll('[aria-label="日志来源筛选"] button'); // i18n-keep
		await fireEvent.click(sourceGroup[1]); // GUI
		expect(screen.getByText('error line')).toBeInTheDocument();

		// reset the level group to all
		const levelGroup = container.querySelectorAll('[aria-label="日志等级筛选"] button'); // i18n-keep
		await fireEvent.click(levelGroup[0]); // All
		expect(screen.getByText('2 lines')).toBeInTheDocument(); // error line + runtime line (the GUI filter excludes gui's info line)
	});

	it('search matches message text; no match shows the empty state and clear filters', async () => {
		logs.add('alpha started', 'info');
		logs.add('beta failed', 'error');
		render(Page);
		const search = screen.getByPlaceholderText('搜索日志内容或时间'); // i18n-keep

		await fireEvent.input(search, { target: { value: 'beta' } });
		expect(screen.getByText('beta failed')).toBeInTheDocument();
		expect(screen.queryByText('alpha started')).not.toBeInTheDocument();
		expect(screen.getByText('1 lines')).toBeInTheDocument();

		await fireEvent.input(search, { target: { value: 'zzz-none' } });
		expect(screen.getByText('没有匹配项')).toBeInTheDocument(); // i18n-keep

		await fireEvent.click(screen.getByRole('button', { name: '清除筛选' })); // i18n-keep
		expect(screen.getByText('2 lines')).toBeInTheDocument();
		expect((search as HTMLInputElement).value).toBe('');
	});

	it('dropped banner shows the cumulative dropped count', async () => {
		render(Page);
		expect(screen.queryByText(/事件缓冲溢出/)).not.toBeInTheDocument(); // i18n-keep

		logs.notifyDropped(7);
		await waitFor(() => {
			expect(screen.getByText(/累计丢弃 7 条事件/)).toBeInTheDocument(); // i18n-keep
		});
	});

	it('clear button resets logs', async () => {
		logs.add('some log', 'info');
		render(Page);
		await fireEvent.click(screen.getByRole('button', { name: '清空' })); // i18n-keep
		expect(get(logs)).toHaveLength(0);
		expect(screen.getByText('还没有日志')).toBeInTheDocument(); // i18n-keep
	});

	it('export creates a download link', async () => {
		logs.add('export-me', 'info');
		const { create, revoke } = installObjectURLStub();
		const clickSpy = vi.spyOn(HTMLAnchorElement.prototype, 'click').mockImplementation(() => {});
		render(Page);

		await fireEvent.click(screen.getByRole('button', { name: '导出' })); // i18n-keep
		expect(create).toHaveBeenCalledTimes(1);
		expect(clickSpy).toHaveBeenCalledTimes(1);
		expect(revoke).toHaveBeenCalledTimes(1);
		const link = clickSpy.mock.instances[0] as HTMLAnchorElement;
		expect(link.download).toMatch(/^wingman-logs-.+\.txt$/);
		clickSpy.mockRestore();
	});

	it('clicking a log entry copies it to the clipboard; silent when the clipboard is unavailable', async () => {
		const clip = installClipboardStub();
		logs.add('copy this line', 'warning');
		render(Page);
		await fireEvent.click(screen.getByText('copy this line'));
		await waitFor(() => {
			expect(clip.written).toHaveLength(1);
		});
		expect(clip.written[0]).toContain('[WARNING] [gui] copy this line');

		// remove the clipboard: copyEntry's catch stays silent
		delete (navigator as any).clipboard;
		await fireEvent.click(screen.getByText('copy this line'));
		expect(clip.written).toHaveLength(1);
	});

	it('jump button appears for new logs after scrolling away from the bottom', async () => {
		for (let i = 0; i < 5; i++) logs.add(`line-${i}`, 'info');
		const { container } = render(Page);
		const logBox = container.querySelector('.log-container') as HTMLElement;

		// stub scroll geometry: scrolled away from the bottom
		Object.defineProperty(logBox, 'scrollHeight', { value: 1000, configurable: true });
		Object.defineProperty(logBox, 'clientHeight', { value: 200, configurable: true });
		logBox.scrollTop = 100;
		await fireEvent.scroll(logBox);

		logs.add('new log 1', 'info');
		logs.add('new log 2', 'info');
		await waitFor(() => {
			expect(screen.getByText(/2 条新日志/)).toBeInTheDocument(); // i18n-keep
		});

		// clicking returns to the bottom, button disappears
		await fireEvent.click(screen.getByText(/2 条新日志/)); // i18n-keep
		expect(screen.queryByText(/条新日志/)).not.toBeInTheDocument(); // i18n-keep
	});
});
