import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/logs/+page.svelte';
import { logs } from '$lib/stores/logs';

/**
 * Logs page group 2: smart scrolling scroll-back-to-bottom reset, auto-scroll toggle, rAF follow scroll.
 * Filter/export/copy and jump button are covered in logs-page.test.ts.
 */

beforeEach(() => {
	logs.clear();
});

afterEach(() => {
	vi.restoreAllMocks();
});

function stubGeometry(el: HTMLElement, scrollHeight: number, clientHeight: number) {
	Object.defineProperty(el, 'scrollHeight', { value: scrollHeight, configurable: true });
	Object.defineProperty(el, 'clientHeight', { value: clientHeight, configurable: true });
}

async function nextFrame() {
	await new Promise(r => requestAnimationFrame(() => r()));
	await new Promise(r => setTimeout(r, 0));
}

describe('Logs page: smart scrolling', () => {
	it('scrolling back to the bottom clears the unread count and jump button', async () => {
		for (let i = 0; i < 5; i++) logs.add(`line-${i}`, 'info');
		const { container } = render(Page);
		const logBox = container.querySelector('.log-container') as HTMLElement;

		// scroll up away from the bottom → userScrolled
		stubGeometry(logBox, 1000, 200);
		logBox.scrollTop = 100;
		await fireEvent.scroll(logBox);

		logs.add('new log', 'info');
		await waitFor(() => {
			expect(screen.getByText(/1 条新日志/)).toBeInTheDocument(); // i18n-keep
		});

		// scroll back to bottom → handleScroll resets userScrolled/newCount, button disappears
		logBox.scrollTop = 1000 - 200;
		await fireEvent.scroll(logBox);
		expect(screen.queryByText(/条新日志/)).not.toBeInTheDocument(); // i18n-keep
	});

	it('with auto-scroll off, new logs trigger no follow scroll and no unread count', async () => {
		for (let i = 0; i < 3; i++) logs.add(`base-${i}`, 'info');
		const { container } = render(Page);
		const logBox = container.querySelector('.log-container') as HTMLElement;
		stubGeometry(logBox, 1000, 200);

		const auto = screen.getByRole('checkbox', { name: '自动滚动' }) as HTMLInputElement; // i18n-keep
		expect(auto.checked).toBe(true);
		await fireEvent.click(auto);
		expect(auto.checked).toBe(false);

		// even when scrolled away from the bottom, auto-scroll off makes the effect return early: no unread count
		logBox.scrollTop = 0;
		await fireEvent.scroll(logBox);
		logs.add('silent log', 'info');
		await nextFrame();
		expect(screen.queryByText(/条新日志/)).not.toBeInTheDocument(); // i18n-keep
	});

	it('new logs follow-scroll to the bottom via rAF when the user has not scrolled up', async () => {
		logs.add('initial', 'info');
		const { container } = render(Page);
		const logBox = container.querySelector('.log-container') as HTMLElement;
		stubGeometry(logBox, 1000, 200);
		expect(logBox.scrollTop).toBe(0);

		logs.add('appended', 'info');
		await waitFor(() => {
			expect(screen.getByText('appended')).toBeInTheDocument();
		});
		await nextFrame();
		expect(logBox.scrollTop).toBe(1000);
	});
});
