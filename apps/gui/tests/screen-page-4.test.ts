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

/** Screen preview page, group 4: empty-image/empty-context canvas creation paths, zero-rect defense, zero-width region overlay hiding. */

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

describe('screen preview page: empty-value canvas creation paths', () => {
	it('does not create a canvas when the image naturalWidth is 0', async () => {
		render(Page);
		const img = await waitImg();
		// complete=true but naturalWidth=0: the if check fails and falls to onload, where draw early-returns again
		makeImgLoaded(img, 0, 0);
		stubRect(img, 0, 0, RECT_W, RECT_H);
		await fireEvent.load(img);
		await fireEvent.load(img);
		await new Promise(r => setTimeout(r, 50));

		const surface = screen.getByRole('img', { name: SURFACE_LABEL });
		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.pointerUp(surface, { pointerId: 1 });
		// hasImage=false, so no coordinates are recorded
		expect(screen.queryByText('128, 72')).not.toBeInTheDocument();
	});

	it('does not create a canvas when the offscreen context cannot be acquired', async () => {
		// after reinstalling the stub, make it return null immediately: draw sees a null getContext and early-returns
		const proto = (window as any).HTMLCanvasElement.prototype;
		proto.getContext = vi.fn(() => null);
		render(Page);
		const img = await waitImg();
		makeImgLoaded(img, 1280, 720);
		stubRect(img, 0, 0, RECT_W, RECT_H);
		await fireEvent.load(img);
		await new Promise(r => setTimeout(r, 50));
		expect(screen.queryByText('128, 72')).not.toBeInTheDocument();
	});
});

describe('screen preview page: pointer movement before readiness', () => {
	it('pointermove is intercepted by the hasImage guard before the canvas exists', async () => {
		render(Page);
		const img = await waitImg();
		makeImgLoaded(img, 1280, 720);
		stubRect(img, 0, 0, RECT_W, RECT_H);
		// no load event fired, so the offscreen canvas is not created
		const surface = screen.getByRole('img', { name: SURFACE_LABEL });
		await fireEvent.pointerMove(surface, { clientX: 64, clientY: 36, pointerId: 1 });
		await new Promise(r => setTimeout(r, 50));
		// no hover readout appears
		expect(screen.queryByText('640,360')).not.toBeInTheDocument();
	});
});

describe('screen preview page: zero-width region', () => {
	it('clearing the region width hides the overlay and disables the Copy Region button', async () => {
		render(Page);
		const img = await waitImg();
		makeImgLoaded(img, 1280, 720);
		stubRect(img, 0, 0, RECT_W, RECT_H);
		await fireEvent.load(img);
		await new Promise(r => setTimeout(r, 0));

		// by default the region is the full image (overlay visible); clearing W hides the overlay
		const overlay = document.querySelector('.region-overlay') as HTMLElement;
		expect(overlay.getAttribute('style')).not.toContain('display: none');

		const wInput = screen.getByLabelText('W') as HTMLInputElement;
		await fireEvent.input(wInput, { target: { value: '' } });
		await new Promise(r => setTimeout(r, 0));
		expect(overlay.getAttribute('style')).toContain('display: none');
		// Copy Region is disabled; Center on Coordinates is also disabled without a pointer
		expect(screen.getByRole('button', { name: '复制区域' })).toBeDisabled(); // i18n-keep
		expect(screen.getByRole('button', { name: '以坐标为中心' })).toBeDisabled(); // i18n-keep
	});
});
