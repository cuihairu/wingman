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

/** Screen preview page, group 5: zero-size screenshot overlay hiding, readPixel second context-acquisition failure, coordinate clearing, and Center on Coordinates. */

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

describe('screen preview page: zero-size screenshot (invoke mode)', () => {
	it('hides the region overlay when the screenshot width and height are 0', async () => {
		vi.resetModules();
		localStorage.removeItem('wingman-settings');
		localStorage.removeItem('wingman.theme');
		(window as any).__TAURI_INVOKE__ = vi.fn((cmd: string) => {
			if (cmd === 'capture_screenshot') {
				return {
					image: 'data:image/png;base64,shot',
					width: 0,
					height: 0,
					region: { x: 0, y: 0, width: 0, height: 0 },
					timestamp: Date.now(),
				};
			}
			if (cmd === 'list_monitors') return [];
			return {};
		});
		const pageMod = await import('../src/routes/screen/+page.svelte');
		const { render, screen, waitFor } = await import('@testing-library/svelte');
		render(pageMod.default as any);
		await waitFor(() => {
			const overlay = document.querySelector('.region-overlay') as HTMLElement;
			expect(overlay).toBeTruthy();
			expect(overlay.getAttribute('style')).toContain('display: none');
		});
		// the fresh module render is not covered by the global afterEach cleanup, so clean manually to avoid polluting later tests
		document.body.innerHTML = '';
	});
});

describe('screen preview page: readPixel context acquisition failure', () => {
	it('color picking yields null when the second context acquisition returns null after the offscreen canvas is created', async () => {
		// the first getContext (creating the canvas) succeeds; later calls (readPixel) return null
		const proto = (window as any).HTMLCanvasElement.prototype;
		const real = proto.getContext;
		let calls = 0;
		proto.getContext = vi.fn((...args: unknown[]) => {
			calls += 1;
			return calls <= 1 ? real.apply(proto, args) : null;
		});

		render(Page);
		const img = await waitImg();
		makeImgLoaded(img, 1280, 720);
		stubRect(img, 0, 0, RECT_W, RECT_H);
		await fireEvent.load(img);
		await new Promise(r => setTimeout(r, 50));

		const surface = screen.getByRole('img', { name: SURFACE_LABEL });
		await fireEvent.pointerMove(surface, { clientX: 64, clientY: 36, pointerId: 1 });
		await new Promise(r => setTimeout(r, 50));
		// readPixel returns null, so the hover readout shows no swatch
		expect(document.querySelector('.hover-readout .swatch')).toBeNull();
	});

	it('when the picked color is null the coordinate card shows but the picked-color area stays hidden', async () => {
		// the canvas is created successfully, then readPixel gets a null context, so pointer.color = null
		const proto = (window as any).HTMLCanvasElement.prototype;
		const real = proto.getContext;
		let calls = 0;
		proto.getContext = vi.fn((...args: unknown[]) => {
			calls += 1;
			return calls <= 1 ? real.apply(proto, args) : null;
		});

		render(Page);
		const img = await waitImg();
		makeImgLoaded(img, 1280, 720);
		stubRect(img, 0, 0, RECT_W, RECT_H);
		await fireEvent.load(img);
		await new Promise(r => setTimeout(r, 50));

		const surface = screen.getByRole('img', { name: SURFACE_LABEL });
		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.pointerUp(surface, { pointerId: 1 });
		await waitFor(() => {
			expect(screen.getByText('128, 72')).toBeInTheDocument();
		});
		// pointer exists but color is null: the picked-color result is not rendered (.picked-color hidden)
		expect(document.querySelector('.coordinate-card')).toBeTruthy();
		expect(document.querySelector('.picked-color')).toBeNull();
	});
});

describe('screen preview page: coordinate inputs and Center on Coordinates', () => {
	it('Center on Coordinates falls back to default dimensions after the region width/height are cleared', async () => {
		render(Page);
		const img = await waitImg();
		makeImgLoaded(img, 1280, 720);
		stubRect(img, 0, 0, RECT_W, RECT_H);
		await fireEvent.load(img);
		await new Promise(r => setTimeout(r, 50));

		// pick coordinates with a click (Center on Coordinates only works once a pointer exists)
		const surface = screen.getByRole('img', { name: SURFACE_LABEL });
		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.pointerUp(surface, { pointerId: 1 });
		await waitFor(() => {
			expect(screen.getByText('128, 72')).toBeInTheDocument();
		});

		// clearing W/H makes region.width||240 / height||160 fall back to the default sizes
		const wInput = screen.getByLabelText('W') as HTMLInputElement;
		await fireEvent.input(wInput, { target: { value: '' } });
		const hInput = screen.getByLabelText('H') as HTMLInputElement;
		await fireEvent.input(hInput, { target: { value: '' } });
		await fireEvent.click(screen.getByRole('button', { name: '以坐标为中心' })); // i18n-keep
		await new Promise(r => setTimeout(r, 50));

		expect((screen.getByLabelText('W') as HTMLInputElement).value).toBe('240');
		expect((screen.getByLabelText('H') as HTMLInputElement).value).toBe('160');
	});
});

