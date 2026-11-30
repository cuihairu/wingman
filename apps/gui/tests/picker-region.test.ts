import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import RegionPicker from '$lib/components/RegionPicker.svelte';
import { logs } from '$lib/stores/logs';
import {
	installCanvasStub,
	installPointerCaptureStub,
	installTolerantStyleAttrStub,
	makeImgLoaded,
	readyPickerModal,
	stubRect,
	uninstallTolerantStyleAttrStub,
} from './helpers/test-utils';

/**
 * Full region-mode path of ScreenPickerModal (via the RegionPicker pick entry):
 * pre-ready interception, zero-rect drag, too-small region, valid drag backfill, empty-region confirm guard, pixel canvas creation failure.
 * The color-mode main path is covered by the picker modal tests in triggers-page-3.
 */

const PICK_BTN_TITLE = '从屏幕截图上拖拽选择区域'; // i18n-keep
const CONTAINER_LABEL = '屏幕截图，拖拽选择区域'; // i18n-keep

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
	installPointerCaptureStub();
	installTolerantStyleAttrStub();
	installCanvasStub();
	logs.clear();
});

afterEach(() => {
	uninstallTolerantStyleAttrStub();
	vi.restoreAllMocks();
});

async function openPicker() {
	render(RegionPicker, { props: { value: { x: 0, y: 0, width: 0, height: 0 } } });
	await fireEvent.click(screen.getByTitle(PICK_BTN_TITLE));
	await screen.findByRole('dialog');
}

describe('ScreenPickerModal region mode', () => {
	it('pointerdown/move are intercepted before the canvas is ready and never start a drag', async () => {
		await openPicker();
		const img = await waitFor(() => screen.getByRole('img', { name: '屏幕截图' })) as HTMLImageElement; // i18n-keep
		makeImgLoaded(img, 1280, 720);
		stubRect(img, 0, 0, 128, 72);
		// load not fired yet, so ready stays false
		const container = screen.getByRole('img', { name: CONTAINER_LABEL });
		await fireEvent.pointerDown(container, { clientX: 20, clientY: 10, pointerId: 1 });
		await fireEvent.pointerMove(container, { clientX: 40, clientY: 20, pointerId: 1 });
		await fireEvent.pointerUp(container, { pointerId: 1 });
		await new Promise(r => setTimeout(r, 50));
		// no drag rect, confirm stays disabled
		expect(document.querySelector('.sel-rect.dragging')).not.toBeInTheDocument();
		expect(screen.getByRole('button', { name: '确定' })).toBeDisabled(); // i18n-keep
	});

	it('drag coordinate conversion returns null with a zero image rect and no region is produced', async () => {
		await openPicker();
		await readyPickerModal(0, 0);
		const container = screen.getByRole('img', { name: CONTAINER_LABEL });
		await fireEvent.pointerDown(container, { clientX: 20, clientY: 10, pointerId: 1 });
		await fireEvent.pointerMove(container, { clientX: 40, clientY: 20, pointerId: 1 });
		await fireEvent.pointerUp(container, { pointerId: 1 });
		await new Promise(r => setTimeout(r, 50));
		expect(screen.getByRole('button', { name: '确定' })).toBeDisabled(); // i18n-keep
	});

	it('a drag shorter than 2px is judged an invalid region', async () => {
		await openPicker();
		await readyPickerModal();
		const container = screen.getByRole('img', { name: CONTAINER_LABEL });
		// press and release at the same point, width/height 0, so selectedRegion stays null
		await fireEvent.pointerDown(container, { clientX: 20, clientY: 10, pointerId: 1 });
		await fireEvent.pointerUp(container, { pointerId: 1 });
		await new Promise(r => setTimeout(r, 50));
		expect(screen.getByRole('button', { name: '确定' })).toBeDisabled(); // i18n-keep
	});

	it('confirm click and Enter are both guarded with an empty region', async () => {
		await openPicker();
		await readyPickerModal();
		// no region: confirm is disabled but the handler still runs (confirm guard)
		await fireEvent.click(screen.getByRole('button', { name: '确定' })); // i18n-keep
		await fireEvent.keyDown(window, { key: 'Enter' });
		await new Promise(r => setTimeout(r, 50));
		expect(screen.getByRole('dialog')).toBeInTheDocument();
	});

	it('a valid drag produces a region and backfills RegionPicker', async () => {
		await openPicker();
		await readyPickerModal();
		const container = screen.getByRole('img', { name: CONTAINER_LABEL });

		await fireEvent.pointerDown(container, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.pointerMove(container, { clientX: 64, clientY: 43.2, pointerId: 1 });
		await fireEvent.pointerUp(container, { pointerId: 1 });

		// fixed selection rect renders after release and confirm becomes enabled
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '确定' })).toBeEnabled(); // i18n-keep
		});
		expect(document.querySelector('.sel-rect:not(.dragging)')).toBeInTheDocument();

		await fireEvent.click(screen.getByRole('button', { name: '确定' })); // i18n-keep
		await waitFor(() => {
			expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
		});
		// backfill: image coords 128,72 to 640,432 (1 container px = 10 image px)
		expect((screen.getByLabelText('X') as HTMLInputElement).value).toBe('128');
		expect((screen.getByLabelText('Y') as HTMLInputElement).value).toBe('72');
		expect((screen.getByLabelText('W') as HTMLInputElement).value).toBe('512');
		expect((screen.getByLabelText('H') as HTMLInputElement).value).toBe('360');
	});

	it('re-dragging after a drag overwrites the old region', async () => {
		await openPicker();
		await readyPickerModal();
		const container = screen.getByRole('img', { name: CONTAINER_LABEL });

		// first selection
		await fireEvent.pointerDown(container, { clientX: 10, clientY: 10, pointerId: 1 });
		await fireEvent.pointerMove(container, { clientX: 30, clientY: 30, pointerId: 1 });
		await fireEvent.pointerUp(container, { pointerId: 1 });
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '确定' })).toBeEnabled(); // i18n-keep
		});

		// re-drag: pointerdown clears selectedRegion
		await fireEvent.pointerDown(container, { clientX: 12.8, clientY: 7.2, pointerId: 2 });
		await fireEvent.pointerMove(container, { clientX: 64, clientY: 43.2, pointerId: 2 });
		expect(document.querySelector('.sel-rect.dragging')).toBeInTheDocument();
		await fireEvent.pointerUp(container, { pointerId: 2 });
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '确定' })).toBeEnabled(); // i18n-keep
		});
		expect((screen.getByLabelText('X') as HTMLInputElement).value).toBe('0');
	});

	it('shows an error and a re-capture button when the pixel canvas cannot be created', async () => {
		await openPicker();
		// all getContext calls return null, so prepareCanvas reports the pixel-canvas error
		const proto = (window as any).HTMLCanvasElement.prototype;
		proto.getContext = vi.fn(() => null);
		const img = await waitFor(() => screen.getByRole('img', { name: '屏幕截图' })) as HTMLImageElement; // i18n-keep
		makeImgLoaded(img, 1280, 720);
		stubRect(img, 0, 0, 128, 72);
		await fireEvent.load(img);
		await waitFor(() => {
			expect(screen.getByText('无法创建像素画布')).toBeInTheDocument(); // i18n-keep
		});
		// prototype pollution is overwritten by installCanvasStub in the next beforeEach
	});
});
