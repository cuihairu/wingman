import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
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

/** Screen preview page, group 2: hover/keyboard/copy failure/defensive branches (main interactions in screen-page.test.ts) */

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
	vi.restoreAllMocks();
});

const SURFACE_LABEL = '屏幕截图预览：拖拽框选区域，单击拾取坐标与颜色'; // i18n-keep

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

describe('screen preview page: hover and empty-state branches', () => {
	it('hover readout updates on pointermove and clears on pointerleave', async () => {
		render(Page);
		await readyPage();

		const surface = screen.getByRole('img', { name: SURFACE_LABEL });
		await fireEvent.pointerMove(surface, { clientX: 64, clientY: 36, pointerId: 1 });
		// hover readout (absolute screen coordinates 640,360)
		await waitFor(() => {
			expect(screen.getByText('640,360')).toBeInTheDocument();
		});

		await fireEvent.pointerLeave(surface);
		await waitFor(() => {
			expect(screen.queryByText('640,360')).not.toBeInTheDocument();
		});
	});

	it('clicks before the canvas is ready are intercepted by the hasImage guard and record no coordinates', async () => {
		render(Page);
		await waitFor(() => {
			expect(screen.getByRole('img', { name: '屏幕截图' })).toBeInTheDocument(); // i18n-keep
		});
		const img = screen.getByRole('img', { name: '屏幕截图' }) as HTMLImageElement; // i18n-keep
		makeImgLoaded(img, 1280, 720);
		stubRect(img, 0, 0, RECT_W, RECT_H);
		// without the load event the offscreen canvas is not created, so hasImage=false and pointerdown early-returns
		const surface = screen.getByRole('img', { name: SURFACE_LABEL });
		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.pointerUp(surface, { pointerId: 1 });
		await new Promise(r => setTimeout(r, 50));

		expect(screen.queryByText('128, 72')).not.toBeInTheDocument();
	});

	it('the "Capture Now" button in the empty state triggers a screenshot', async () => {
		let release!: (v: any) => void;
		const gate = new Promise(resolve => { release = resolve; });
		const originalCapture = screenStore.capture.bind(screenStore);
		vi.spyOn(screenStore, 'capture').mockImplementation(async (...args: any[]) => {
			await gate;
			return originalCapture(...(args as []));
		});

		render(Page);
		expect(screen.getByText('尚无截图')).toBeInTheDocument(); // i18n-keep
		await fireEvent.click(screen.getByRole('button', { name: '立即捕获' })); // i18n-keep
		expect(screenStore.capture).toHaveBeenCalled();

		release(undefined);
		await waitFor(() => {
			expect(screen.getByRole('img', { name: '屏幕截图' })).toBeInTheDocument(); // i18n-keep
		});
	});
});

describe('screen preview page: defensive branches and copy failures', () => {
	it('without a screenshot the Select All and Center on Coordinates buttons are clickable but do not change the region', async () => {
		let release!: (v: any) => void;
		const gate = new Promise(resolve => { release = resolve; });
		const originalCapture = screenStore.capture.bind(screenStore);
		vi.spyOn(screenStore, 'capture').mockImplementation(async (...args: any[]) => {
			await gate;
			return originalCapture(...(args as []));
		});
		render(Page);

		await fireEvent.click(screen.getByRole('button', { name: '全图' })); // i18n-keep
		await fireEvent.click(screen.getByRole('button', { name: '以坐标为中心' })); // i18n-keep
		expect(screen.getByLabelText('X')).toHaveValue(0);

		release(undefined);
		await waitFor(() => {
			expect(screen.getByRole('img', { name: '屏幕截图' })).toBeInTheDocument(); // i18n-keep
		});
	});

	it('copying coordinates with an unavailable clipboard writes a warning log', async () => {
		const clip = installClipboardStub();
		clip.rejectWrites();
		render(Page);
		await readyPage();

		const surface = screen.getByRole('img', { name: SURFACE_LABEL });
		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.pointerUp(surface, { pointerId: 1 });
		await waitFor(() => {
			expect(screen.getByText('128, 72')).toBeInTheDocument();
		});

		await fireEvent.click(screen.getAllByRole('button', { name: '复制' })[0]); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'warning' && e.message === '复制失败（剪贴板不可用）')).toBe(true); // i18n-keep
		});
	});

	it('with the match toggle on and an invalid color, the count is 0 and no-match is shown', async () => {
		render(Page);
		await readyPage();

		await fireEvent.click(screen.getByRole('checkbox', { name: '在画面中高亮匹配像素' })); // i18n-keep
		// invalid hex (parseHexColor returns null), so there are no matches
		const colorInput = screen.getByPlaceholderText('#ff0000') as HTMLInputElement;
		await fireEvent.input(colorInput, { target: { value: 'not-a-color' } });
		await waitFor(() => {
			expect(screen.getByText('无匹配像素')).toBeInTheDocument(); // i18n-keep
		});
	});
});
