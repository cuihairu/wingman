import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import { get } from 'svelte/store';
import Page from '../src/routes/screen/+page.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';
import { screen as screenStore } from '$lib/stores/screen';
import {
	installCanvasStub,
	installClipboardStub,
	installPointerCaptureStub,
	installTolerantStyleAttrStub,
	makeImgLoaded,
	stubRect,
	uninstallTolerantStyleAttrStub,
} from './helpers/test-utils';

/// A 128x72 container represents a 1280x720 screenshot (1 container px = 10 image px)
const RECT_W = 128;
const RECT_H = 72;

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	installPointerCaptureStub();
	installTolerantStyleAttrStub();
	installCanvasStub();
	logs.clear();
	screenStore.clear();
	await connection.disconnect();
});

afterEach(() => {
	uninstallTolerantStyleAttrStub();
	screenStore.clear();
});

/// Wait for the auto capture to appear, then mark img as loaded to trigger prepareCanvas
async function readyPage() {
	await waitFor(() => {
		expect(screen.getByRole('img', { name: '屏幕截图' })).toBeInTheDocument(); // i18n-keep
	});
	const img = screen.getByRole('img', { name: '屏幕截图' }) as HTMLImageElement; // i18n-keep
	makeImgLoaded(img, 1280, 720);
	stubRect(img, 0, 0, RECT_W, RECT_H);
	await fireEvent.load(img);
	await new Promise(r => setTimeout(r, 0));
	return img;
}

describe('screen preview page (dev mode)', () => {
	it('captures automatically on mount and shows preview info and dev status', async () => {
		// the dev fallback screenshot completes synchronously in the mount effect, so there is no "Waiting for screenshot" empty state (covered by a separate test)
		render(Page);
		await waitFor(() => {
			// the toolbar span also carries a "· time" suffix
			expect(screen.getByText(/1280x720 @ 0,0/)).toBeInTheDocument();
		});
		expect(screen.getByText('dev fallback')).toBeInTheDocument();
		// listMonitors hint in dev mode
		expect(screen.getByText('runtime 未连接，仅显示开发预览')).toBeInTheDocument(); // i18n-keep
	});

	it('the highlight toggle is available once ready; black pixels matching a black target count all pixels', async () => {
		const contexts = installCanvasStub();
		render(Page);
		const img = await readyPage();

		const checkbox = screen.getByRole('checkbox', { name: '在画面中高亮匹配像素' }); // i18n-keep
		expect(checkbox).toBeEnabled();
		expect(checkbox).not.toBeChecked();

		// default target #3fb950 vs black pixels, so there are no matches
		await fireEvent.click(checkbox);
		await waitFor(() => {
			expect(screen.getByText('无匹配像素')).toBeInTheDocument(); // i18n-keep
		});

		// target changed to black, so all 1280*720 pixels match
		const colorInput = screen.getByPlaceholderText('#ff0000') as HTMLInputElement;
		await fireEvent.input(colorInput, { target: { value: '#000000' } });
		await waitFor(() => {
			expect(screen.getByText('921,600')).toBeInTheDocument();
		});
		// putImageData has run on the highlight layer
		await waitFor(() => {
			expect(contexts.some(c => c.putImageData.mock.calls.length > 0)).toBe(true);
		});
		expect(img).toBeInTheDocument();
	});

	it('dragging a region syncs RegionPicker and the overlay label', async () => {
		render(Page);
		await readyPage();

		const surface = screen.getByRole('img', { name: '屏幕截图预览：拖拽框选区域，单击拾取坐标与颜色' }); // i18n-keep
		await fireEvent.pointerDown(surface, { clientX: 10, clientY: 5, pointerId: 1 });
		await fireEvent.pointerMove(surface, { clientX: 30, clientY: 15, pointerId: 1 });
		// size label while dragging (image coordinate delta 200x100)
		expect(screen.getByText('200×100')).toBeInTheDocument();

		await fireEvent.pointerUp(surface, { pointerId: 1 });
		await waitFor(() => {
			expect(screen.getByLabelText('X')).toHaveValue(100);
		});
		expect(screen.getByLabelText('Y')).toHaveValue(50);
		expect(screen.getByLabelText('W')).toHaveValue(200);
		expect(screen.getByLabelText('H')).toHaveValue(100);
		expect(screen.getByText('100,50 · 200x100')).toBeInTheDocument();
	});

	it('clicking picks coordinates and color, which can be copied or set as the search color', async () => {
		const clip = installClipboardStub();
		render(Page);
		await readyPage();

		const surface = screen.getByRole('img', { name: '屏幕截图预览：拖拽框选区域，单击拾取坐标与颜色' }); // i18n-keep
		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.pointerUp(surface, { pointerId: 1 });

		// absolute screen coordinate card (default black pixel)
		expect(screen.getByText('128, 72')).toBeInTheDocument();
		expect(screen.queryByText('点击截图区域以记录坐标。')).not.toBeInTheDocument(); // i18n-keep

		// copy coordinates
		const copyButtons = screen.getAllByRole('button', { name: '复制' }); // i18n-keep
		await fireEvent.click(copyButtons[0]); // copy coordinates
		await waitFor(() => {
			expect(clip.written).toContain('128,72');
		});

		// set as search color and the ColorPicker target input syncs
		await fireEvent.click(screen.getByRole('button', { name: '设为查找颜色' })); // i18n-keep
		expect((screen.getByPlaceholderText('#ff0000') as HTMLInputElement).value).toBe('#000000');

		// copy the picked color (the clipboard gets the bare hex value and a "Color copied" message goes to the log)
		const colorCopyButtons = screen.getAllByRole('button', { name: '复制' }); // i18n-keep
		await fireEvent.click(colorCopyButtons[colorCopyButtons.length - 1]);
		await waitFor(() => {
			expect(clip.written).toContain('#000000');
		});
		expect(get(logs).some(e => e.message === '已复制颜色: #000000')).toBe(true); // i18n-keep
	});

	it('Center on Coordinates generates a region and Select All restores the full screenshot region', async () => {
		render(Page);
		await readyPage();

		const surface = screen.getByRole('img', { name: '屏幕截图预览：拖拽框选区域，单击拾取坐标与颜色' }); // i18n-keep
		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.pointerUp(surface, { pointerId: 1 });

		// shrink the region to 240x160 via RegionPicker oninput, then center on coordinates around (128,72), clamped at 0
		await fireEvent.input(screen.getByLabelText('W'), { target: { value: '240' } });
		await fireEvent.input(screen.getByLabelText('H'), { target: { value: '160' } });
		await fireEvent.click(screen.getByRole('button', { name: '以坐标为中心' })); // i18n-keep
		expect(screen.getByLabelText('X')).toHaveValue(8);
		expect(screen.getByLabelText('Y')).toHaveValue(0);
		expect(screen.getByLabelText('W')).toHaveValue(240);
		expect(screen.getByLabelText('H')).toHaveValue(160);

		// select all
		await fireEvent.click(screen.getByRole('button', { name: '全图' })); // i18n-keep
		expect(screen.getByLabelText('X')).toHaveValue(0);
		expect(screen.getByLabelText('W')).toHaveValue(1280);
		expect(screen.getByLabelText('H')).toHaveValue(720);
		expect(screen.getByText('0,0 · 1280x720')).toBeInTheDocument();

		// copy region
		const clip = installClipboardStub();
		await fireEvent.click(screen.getByRole('button', { name: '复制区域' })); // i18n-keep
		await waitFor(() => {
			expect(clip.written).toContain('0,0,1280,720');
		});
	});

	it('the refresh screenshot button writes a success log', async () => {
		render(Page);
		await readyPage();

		await fireEvent.click(screen.getByRole('button', { name: '刷新截图' })); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'success' && e.message === '已刷新屏幕预览: 1280x720')).toBe(true); // i18n-keep
		});
	});

	it('the auto-refresh toggle creates and clears the polling timer', async () => {
		// Bind the real implementation before installing fake timers, with the spy passing calls through,
		// to avoid interference between fake timers and the real async chain of mount effect -> capture -> store.set -> effect re-entry
		// causing a microtask storm (OOM).
		const realCapture = screenStore.capture.bind(screenStore);
		vi.useFakeTimers();
		try {
			const captureSpy = vi.spyOn(screenStore, 'capture').mockImplementation(async (...args: any[]) => {
				return (realCapture as any)(...args);
			});
			render(Page);
			// auto capture once on mount (already completed under the real timer; wait for the first post-mount frame here)
			await vi.advanceTimersByTimeAsync(0);
			captureSpy.mockClear();

			const toggle = screen.getByRole('checkbox', { name: '实时刷新' }); // i18n-keep
			await fireEvent.click(toggle);
			await vi.advanceTimersByTimeAsync(1500);
			await vi.advanceTimersByTimeAsync(1500);
			expect(captureSpy).toHaveBeenCalledTimes(2);

			await fireEvent.click(toggle); // turn off, which clears the timer
			await vi.advanceTimersByTimeAsync(5000);
			expect(captureSpy).toHaveBeenCalledTimes(2);
		} finally {
			vi.useRealTimers();
			vi.mocked(screenStore.capture).mockRestore();
		}
	});

	it('the empty state offers a Capture Now button when there is no screenshot', async () => {
		let release!: (v: any) => void;
		const gate = new Promise(resolve => { release = resolve; });
		const originalCapture = screenStore.capture.bind(screenStore);
		vi.spyOn(screenStore, 'capture').mockImplementation(async (...args: any[]) => {
			await gate;
			return originalCapture(...(args as []));
		});

		render(Page);
		expect(screen.getByText('尚无截图')).toBeInTheDocument(); // i18n-keep

		release(undefined);
		await waitFor(() => {
			expect(screen.getByRole('img', { name: '屏幕截图' })).toBeInTheDocument(); // i18n-keep
		});
	});
});
