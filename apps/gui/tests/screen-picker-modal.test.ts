import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import ScreenPickerModal from '../src/lib/components/ScreenPickerModal.svelte';
import { screen as screenStore } from '$lib/stores/screen';
import { installCanvasStub, installPointerCaptureStub, installTolerantStyleAttrStub, readyPickerModal, uninstallTolerantStyleAttrStub } from './helpers/test-utils';

/// The dev screenshot is 1280x720 with region origin (0,0). The container renders at 128x72, so 1 container px = 10 image px
const RECT_W = 128;
const RECT_H = 72;

async function readyModal() {
	return readyPickerModal(RECT_W, RECT_H);
}

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
	installPointerCaptureStub();
	installTolerantStyleAttrStub();
	screenStore.clear();
});

afterEach(() => {
	uninstallTolerantStyleAttrStub();
	screenStore.clear();
});

describe('ScreenPickerModal (color mode)', () => {
	/// every canvas getImageData returns a red pixel
	function redPixel(x: number, y: number, w: number, h: number) {
		const data = new Uint8ClampedArray(w * h * 4);
		for (let i = 0; i < data.length; i += 4) {
			data[i] = 255;
		}
		return { data, width: w, height: h };
	}

	it('shows a capturing hint while loading, then the title and hint, with Confirm initially disabled', async () => {
		const onconfirm = vi.fn();
		const onclose = vi.fn();
		render(ScreenPickerModal, { props: { mode: 'color', onconfirm, onclose } });

		expect(screen.getByText('正在捕获屏幕...')).toBeInTheDocument(); // i18n-keep
		await waitFor(() => {
			expect(screen.getByText('拾取屏幕颜色')).toBeInTheDocument(); // i18n-keep
		});
		expect(screen.getByText('移动鼠标查看放大像素，点击拾取颜色')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByRole('button', { name: '确定' })).toBeDisabled(); // i18n-keep
	});

	it('hover shows crosshairs and the coordinate readout with magnifier drawing; confirm is possible after picking', async () => {
		const contexts = installCanvasStub(redPixel);
		const onconfirm = vi.fn();
		const onclose = vi.fn();
		render(ScreenPickerModal, { props: { mode: 'color', onconfirm, onclose } });
		const img = await readyModal();

		const surface = screen.getByRole('img', { name: '屏幕截图，点击拾取颜色' }); // i18n-keep
		// the first move renders the magnifier canvas; only the second move can perform drawing
		await fireEvent.pointerMove(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await waitFor(() => {
			expect(screen.getByText('#ff0000')).toBeInTheDocument();
		});
		await fireEvent.pointerMove(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		// the magnifier drawImage(offscreen, sx, sy, 9, 9, 0, 0, 135, 135) is a 9-argument call
		await waitFor(() => {
			expect(contexts.some(c => c.drawImage.mock.calls.some(call => call.length === 9))).toBe(true);
		});
		expect(surface.parentElement!.querySelector('.crosshair-v')).toBeInTheDocument();
		expect(surface.parentElement!.querySelector('.crosshair-h')).toBeInTheDocument();
		expect(surface.parentElement!.querySelector('.magnifier')).toBeInTheDocument();
		expect(screen.getByText('128,72')).toBeInTheDocument(); // absolute screen coordinate readout

		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '确定' })).toBeEnabled(); // i18n-keep
		});
		expect(surface.parentElement!.querySelector('.picked-mark')).toBeInTheDocument();

		await fireEvent.click(screen.getByRole('button', { name: '确定' })); // i18n-keep
		expect(onconfirm).toHaveBeenCalledWith({ color: '#ff0000', position: { x: 128, y: 72 } });
		expect(onclose).not.toHaveBeenCalled();
	});

	it('Enter confirms (not before picking) and Esc cancels', async () => {
		installCanvasStub();
		const onconfirm = vi.fn();
		const onclose = vi.fn();
		render(ScreenPickerModal, { props: { mode: 'color', onconfirm, onclose } });
		await readyModal();

		// Enter does not trigger onconfirm before a color is picked
		await fireEvent.keyDown(window, { key: 'Enter' });
		expect(onconfirm).not.toHaveBeenCalled();

		const surface = screen.getByRole('img', { name: '屏幕截图，点击拾取颜色' }); // i18n-keep
		await fireEvent.pointerDown(surface, { clientX: 0, clientY: 0, pointerId: 1 });
		await fireEvent.keyDown(window, { key: 'Enter' });
		expect(onconfirm).toHaveBeenCalledTimes(1);
		// default black pixel
		expect(onconfirm).toHaveBeenCalledWith({ color: '#000000', position: { x: 0, y: 0 } });

		await fireEvent.keyDown(window, { key: 'Escape' });
		expect(onclose).toHaveBeenCalledTimes(1);
	});

	it('both the Cancel button and the top-right ✕ call onclose', async () => {
		installCanvasStub();
		const onconfirm = vi.fn();
		const onclose = vi.fn();
		render(ScreenPickerModal, { props: { mode: 'color', onconfirm, onclose } });
		await readyModal();
		await fireEvent.click(screen.getByRole('button', { name: '取消' })); // i18n-keep
		expect(onclose).toHaveBeenCalledTimes(1);
		await fireEvent.click(screen.getByRole('button', { name: '✕' }));
		expect(onclose).toHaveBeenCalledTimes(2);
	});

	it('a capture failure shows the error and Recapture buttons; a successful retry restores the screenshot', async () => {
		installCanvasStub();
		const originalCapture = screenStore.capture.bind(screenStore);
		let fail = true;
		vi.spyOn(screenStore, 'capture').mockImplementation(async (...args: any[]) => {
			if (fail) return null;
			return originalCapture(...(args as []));
		});
		const onconfirm = vi.fn();
		const onclose = vi.fn();
		render(ScreenPickerModal, { props: { mode: 'region', onconfirm, onclose } });

		await waitFor(() => {
			expect(screen.getByText('截图失败，请确认 runtime 已连接')).toBeInTheDocument(); // i18n-keep
		});
		// the error branch and the footer each have a retry button
		expect(screen.getAllByRole('button', { name: '重新截图' })).toHaveLength(2); // i18n-keep

		fail = false;
		await fireEvent.click(screen.getAllByRole('button', { name: '重新截图' })[0]); // i18n-keep
		await waitFor(() => {
			expect(screen.getByRole('img', { name: '屏幕截图' })).toBeInTheDocument(); // i18n-keep
		});
		expect(screen.queryByText('截图失败，请确认 runtime 已连接')).not.toBeInTheDocument(); // i18n-keep
	});
});

describe('ScreenPickerModal (region mode)', () => {
	async function ready(onconfirm: (r: any) => void, onclose: () => void) {
		installCanvasStub();
		render(ScreenPickerModal, { props: { mode: 'region', onconfirm, onclose } });
		return readyModal();
	}

	it('shows the default hint text with Confirm initially disabled', async () => {
		await ready(vi.fn(), vi.fn());
		expect(screen.getByText('拾取屏幕区域')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('在截图上按住鼠标拖拽选择区域，松开后可调整或重新拖拽')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByRole('button', { name: '确定' })).toBeDisabled(); // i18n-keep
	});

	it('dragging creates a region with a size label; confirm reports absolute screen coordinates', async () => {
		const onconfirm = vi.fn();
		const onclose = vi.fn();
		await ready(onconfirm, onclose);

		const surface = screen.getByRole('img', { name: '屏幕截图，拖拽选择区域' }); // i18n-keep
		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.pointerMove(surface, { clientX: 38.4, clientY: 36, pointerId: 1 });

		// while dragging: the temporary rect shows the image coordinate delta 256x288
		expect(screen.getByText('256×288')).toBeInTheDocument();
		expect(surface.parentElement!.querySelector('.sel-rect.dragging')).toBeInTheDocument();

		await fireEvent.pointerUp(surface, { pointerId: 1 });
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '确定' })).toBeEnabled(); // i18n-keep
		});
		expect(screen.getByText('128,72 · 256×288')).toBeInTheDocument();
		expect(surface.parentElement!.querySelector('.sel-rect.dragging')).toBeNull();

		await fireEvent.click(screen.getByRole('button', { name: '确定' })); // i18n-keep
		expect(onconfirm).toHaveBeenCalledWith({ region: { x: 128, y: 72, width: 256, height: 288 } });
	});

	it('a drag under 2px creates no region and Confirm stays disabled', async () => {
		const onconfirm = vi.fn();
		await ready(onconfirm, vi.fn());

		const surface = screen.getByRole('img', { name: '屏幕截图，拖拽选择区域' }); // i18n-keep
		// 1 container px = 10 image px: a 1px container delta produces only a 1px image delta, below the 2px threshold
		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.pointerMove(surface, { clientX: 12.9, clientY: 7.3, pointerId: 1 });
		await fireEvent.pointerUp(surface, { pointerId: 1 });

		expect(screen.getByRole('button', { name: '确定' })).toBeDisabled(); // i18n-keep
		expect(onconfirm).not.toHaveBeenCalled();
		// Enter also does not confirm without a region
		await fireEvent.keyDown(window, { key: 'Enter' });
		expect(onconfirm).not.toHaveBeenCalled();
	});

	it('Esc closes without confirming', async () => {
		const onconfirm = vi.fn();
		const onclose = vi.fn();
		await ready(onconfirm, onclose);
		await fireEvent.keyDown(window, { key: 'Escape' });
		expect(onclose).toHaveBeenCalledTimes(1);
		expect(onconfirm).not.toHaveBeenCalled();
	});
});

describe('ScreenPickerModal (footer actions)', () => {
	it('clicking Cancel triggers onclose', async () => {
		installCanvasStub();
		const onconfirm = vi.fn();
		const onclose = vi.fn();
		render(ScreenPickerModal, { props: { mode: 'color', onconfirm, onclose } });
		await readyModal();

		await fireEvent.click(screen.getByRole('button', { name: '取消' })); // i18n-keep
		expect(onclose).toHaveBeenCalledTimes(1);
		expect(onconfirm).not.toHaveBeenCalled();
	});

	it('clicking Recapture triggers the full refresh chain', async () => {
		installCanvasStub();
		const onconfirm = vi.fn();
		const onclose = vi.fn();
		render(ScreenPickerModal, { props: { mode: 'color', onconfirm, onclose } });
		await readyModal();

		await fireEvent.click(screen.getByRole('button', { name: '重新截图' })); // i18n-keep
		// refresh resets the selection state and recaptures, restoring the ready hint
		await waitFor(() => {
			expect(screen.getByText('拾取屏幕颜色')).toBeInTheDocument(); // i18n-keep
		});
		expect(onclose).not.toHaveBeenCalled();
	});
});
