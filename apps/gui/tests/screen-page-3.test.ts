import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/screen/+page.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';
import { screen as screenStore } from '$lib/stores/screen';
import {
	installCanvasStub,
	installPointerCaptureStub,
	installTolerantStyleAttrStub,
	makeImgLoaded,
	stubRect,
	uninstallTolerantStyleAttrStub,
} from './helpers/test-utils';

/** Screen preview page, group 3: deferred canvas-creation path and defensive branches (main interactions in screen-page.test.ts) */

const RECT_W = 128;
const RECT_H = 72;
const SURFACE_LABEL = '屏幕截图预览：拖拽框选区域，单击拾取坐标与颜色'; // i18n-keep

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

async function waitImg(): Promise<HTMLImageElement> {
	await waitFor(() => {
		expect(screen.getByRole('img', { name: '屏幕截图' })).toBeInTheDocument(); // i18n-keep
	});
	return screen.getByRole('img', { name: '屏幕截图' }) as HTMLImageElement; // i18n-keep
}

async function readyPage() {
	const img = await waitImg();
	makeImgLoaded(img, 1280, 720);
	stubRect(img, 0, 0, RECT_W, RECT_H);
	await fireEvent.load(img);
	await new Promise(r => setTimeout(r, 0));
	return img;
}

describe('screen preview page: canvas creation path', () => {
	it('prepareCanvas defers drawing to onload when the image has not finished loading', async () => {
		render(Page);
		const img = await waitImg();
		// complete=false: prepareCanvas does not draw immediately but attaches img.onload
		Object.defineProperty(img, 'naturalWidth', { value: 1280, configurable: true });
		Object.defineProperty(img, 'naturalHeight', { value: 720, configurable: true });
		Object.defineProperty(img, 'complete', { value: false, configurable: true });
		stubRect(img, 0, 0, RECT_W, RECT_H);

		await fireEvent.load(img);
		// onload has been taken over by draw
		expect(img.onload).toBeTypeOf('function');
		// the canvas is not created before load, so interactions are intercepted by hasImage
		const surface = screen.getByRole('img', { name: SURFACE_LABEL });
		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.pointerUp(surface, { pointerId: 1 });
		expect(screen.queryByText('128, 72')).not.toBeInTheDocument();

		// after the image loads, draw creates the offscreen canvas so picking works
		await fireEvent.load(img);
		await new Promise(r => setTimeout(r, 0));
		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.pointerUp(surface, { pointerId: 1 });
		await waitFor(() => {
			expect(screen.getByText('128, 72')).toBeInTheDocument();
		});
	});
});

describe('screen preview page: pointer coordinate conversion defenses', () => {
	it('pointerdown/move early-return with a zero image rect, leaving picking and hover unchanged', async () => {
		render(Page);
		const img = await readyPage();
		const surface = screen.getByRole('img', { name: SURFACE_LABEL });

		// first pick a point normally
		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.pointerUp(surface, { pointerId: 1 });
		await waitFor(() => {
			expect(screen.getByText('128, 72')).toBeInTheDocument();
		});

		// rect zeroed: eventToImage returns null and both pointerdown/move early-return
		stubRect(img, 0, 0, 0, 0);
		await fireEvent.pointerMove(surface, { clientX: 64, clientY: 36, pointerId: 1 });
		await fireEvent.pointerDown(surface, { clientX: 64, clientY: 36, pointerId: 2 });
		await fireEvent.pointerUp(surface, { pointerId: 2 });
		await new Promise(r => setTimeout(r, 50));

		// the picked coordinates are not overwritten and no hover readout is produced
		expect(screen.getByText('128, 72')).toBeInTheDocument();
		expect(screen.queryByText('640,360')).not.toBeInTheDocument();
	});
});

describe('screen preview page: context acquisition failure defenses', () => {
	it('the magnifier and match highlight early-return without throwing when getContext returns null', async () => {
		render(Page);
		await readyPage();
		const surface = screen.getByRole('img', { name: SURFACE_LABEL });

		// first establish match state via the normal path (stub context all-zero pixels, so 0 hits)
		await fireEvent.click(screen.getByRole('checkbox', { name: '在画面中高亮匹配像素' })); // i18n-keep
		await waitFor(() => {
			expect(screen.getByText('无匹配像素')).toBeInTheDocument(); // i18n-keep
		});

		// then all getContext calls fail (readPixel/drawMagnifier/match effect)
		const proto = (window as any).HTMLCanvasElement.prototype;
		const saved = proto.getContext;
		proto.getContext = vi.fn(() => null);
		try {
			// hover: both readPixel and drawMagnifier get a null context, yet the coordinate readout should still update
			await fireEvent.pointerMove(surface, { clientX: 64, clientY: 36, pointerId: 1 });
			await waitFor(() => {
				expect(screen.getByText('640,360')).toBeInTheDocument();
			});

			// the match effect re-runs (tolerance change) and early-returns on a null ctx, so matchCount stays 0
			const range = document.querySelector('.color-picker input[type="range"]') as HTMLInputElement;
			await fireEvent.input(range, { target: { value: '30' } });
			await new Promise(r => setTimeout(r, 50));
			expect(screen.getByText('无匹配像素')).toBeInTheDocument(); // i18n-keep
		} finally {
			proto.getContext = saved;
		}
	});
});
