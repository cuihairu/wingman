import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent } from '@testing-library/svelte';
import ScreenPickerModal from '$lib/components/ScreenPickerModal.svelte';
import {
	installCanvasStub,
	installPointerCaptureStub,
	installTolerantStyleAttrStub,
	readyPickerModal,
	uninstallTolerantStyleAttrStub,
} from './helpers/test-utils';

/**
 * ScreenPickerModal supplementary paths: pure hover movement without pressing in region mode,
 * canvas context invalidation after color mode becomes ready (readPixel/drawMagnifier early-return, no color in readout),
 * unrelated keys (not Esc/Enter) do not trigger confirm or close.
 */

const CONTAINER_LABEL_REGION = '屏幕截图，拖拽选择区域'; // i18n-keep
const CONTAINER_LABEL_COLOR = '屏幕截图，点击拾取颜色'; // i18n-keep

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
	installPointerCaptureStub();
	installTolerantStyleAttrStub();
	installCanvasStub();
});

afterEach(() => {
	uninstallTolerantStyleAttrStub();
	vi.restoreAllMocks();
});

describe('ScreenPickerModal supplementary paths', () => {
	it('hover movement without pressing does not start a drag in region mode', async () => {
		const onconfirm = vi.fn();
		const onclose = vi.fn();
		render(ScreenPickerModal, { props: { mode: 'region', onconfirm, onclose } });
		await readyPickerModal();
		const container = screen.getByRole('img', { name: CONTAINER_LABEL_REGION });
		// move without pointerdown: exercises the empty else-if (dragStart) side
		await fireEvent.pointerMove(container, { clientX: 30, clientY: 20, pointerId: 1 });
		await new Promise(r => setTimeout(r, 20));
		expect(document.querySelector('.sel-rect.dragging')).not.toBeInTheDocument();
		expect(screen.getByRole('button', { name: '确定' })).toBeDisabled(); // i18n-keep
	});

	it('all contexts invalid after color mode is ready: readPixel/drawMagnifier early-return with no color in readout', async () => {
		const onconfirm = vi.fn();
		const onclose = vi.fn();
		render(ScreenPickerModal, { props: { mode: 'color', onconfirm, onclose } });
		await readyPickerModal();
		// after ready, all getContext calls return null: both readPixel and drawMagnifier take the ctx guard early-return
		(window as any).HTMLCanvasElement.prototype.getContext = vi.fn(() => null);
		const container = screen.getByRole('img', { name: CONTAINER_LABEL_COLOR });
		// first move establishes hoverPos (renders magnifier and readout DOM)
		await fireEvent.pointerMove(container, { clientX: 30, clientY: 20, pointerId: 1 });
		await new Promise(r => setTimeout(r, 20));
		// second move: magnifierEl is bound, drawMagnifier takes the ctx-null early-return
		await fireEvent.pointerMove(container, { clientX: 32, clientY: 22, pointerId: 1 });
		await new Promise(r => setTimeout(r, 20));
		// hoverColor is null: readout has coordinates only, no swatch or hex value
		expect(document.querySelector('.readout-swatch')).not.toBeInTheDocument();
		expect(document.querySelector('.readout-hex')).not.toBeInTheDocument();
		expect(screen.getByRole('dialog')).toBeInTheDocument();
	});

	it('unrelated keys (not Esc/Enter) do not trigger confirm or close', async () => {
		const onconfirm = vi.fn();
		const onclose = vi.fn();
		render(ScreenPickerModal, { props: { mode: 'region', onconfirm, onclose } });
		await readyPickerModal();
		await fireEvent.keyDown(window, { key: 'Tab' });
		await new Promise(r => setTimeout(r, 20));
		expect(onconfirm).not.toHaveBeenCalled();
		expect(onclose).not.toHaveBeenCalled();
		expect(screen.getByRole('dialog')).toBeInTheDocument();
	});
});
