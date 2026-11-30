import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent, waitFor, within } from '@testing-library/svelte';
import Page from '../src/routes/logs/+page.svelte';
import { logs } from '$lib/stores/logs';

/**
 * Logs page group 3: event buffer overflow banner, source filter, RT badge for runtime logs,
 * jump button suppression when auto-scroll is off.
 * Smart scrolling in logs-page-2; filters/export in logs-page.
 */

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
	logs.notifyDropped(0);
});

afterEach(() => {
	vi.restoreAllMocks();
});

function stubGeometry(el: HTMLElement, scrollHeight: number, clientHeight: number) {
	Object.defineProperty(el, 'scrollHeight', { value: scrollHeight, configurable: true });
	Object.defineProperty(el, 'clientHeight', { value: clientHeight, configurable: true });
}

describe('Logs page: event buffer overflow banner', () => {
	it('shows the dropped banner when the dropped count is greater than 0', async () => {
		logs.add('one entry', 'info');
		render(Page);
		expect(screen.queryByText(/累计丢弃/)).not.toBeInTheDocument(); // i18n-keep

		logs.notifyDropped(12);
		await waitFor(() => {
			expect(screen.getByText(/累计丢弃 12 条事件/)).toBeInTheDocument(); // i18n-keep
		});
	});
});

describe('Logs page: source badge and filter', () => {
	it('runtime logs show the RT badge; the source filter keeps runtime only', async () => {
		logs.add('gui log entry', 'info');
		logs.addRuntime('runtime log entry', 'info');
		render(Page);

		// both sources coexist: GUI and RT badges (span.log-source)
		expect(document.querySelector('.log-source.src-gui')).toBeInTheDocument();
		expect(document.querySelector('.log-source.src-runtime')).toBeInTheDocument();

		// source filter (button group switched to Runtime)
		const group = screen.getByRole('group', { name: '日志来源筛选' }); // i18n-keep
		await fireEvent.click(within(group).getByRole('button', { name: 'Runtime' }));
		await waitFor(() => {
			expect(screen.getByText('runtime log entry')).toBeInTheDocument();
		});
		expect(screen.queryByText('gui log entry')).not.toBeInTheDocument();
	});
});

describe('Logs page: no jump button when auto-scroll is off', () => {
	it('no jump button appears even when scrolled up after autoScroll is off', async () => {
		logs.add('initial', 'info');
		const { container } = render(Page);
		const logBox = container.querySelector('.log-container') as HTMLElement;
		stubGeometry(logBox, 1000, 200);

		const auto = screen.getByRole('checkbox', { name: '自动滚动' }) as HTMLInputElement; // i18n-keep
		await fireEvent.click(auto);

		logBox.scrollTop = 0;
		await fireEvent.scroll(logBox);
		logs.add('offscreen log', 'info');
		await new Promise(r => setTimeout(r, 50));
		// {#if autoScroll && userScrolled && newCount > 0}: autoScroll=false → button never appears
		expect(screen.queryByText(/条新日志/)).not.toBeInTheDocument(); // i18n-keep
	});
});

describe('Logs page: regular scroll while at the bottom and not scrolled up', () => {
	it('scroll events are a no-op when the container is at the bottom and not scrolled up; no jump button', async () => {
		logs.add('initial', 'info');
		const { container } = render(Page);
		const logBox = container.querySelector('.log-container') as HTMLElement;
		// default scrollTop=0 and scrollHeight-clientHeight=0 → isAtBottom is true,
		// userScrolled still false → the empty else side of if (userScrolled) inside handleScroll
		await fireEvent.scroll(logBox);
		await new Promise(r => setTimeout(r, 50));
		expect(screen.queryByText(/条新日志/)).not.toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('initial')).toBeInTheDocument();
	});
});
