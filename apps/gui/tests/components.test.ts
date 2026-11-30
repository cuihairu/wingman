import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent } from '@testing-library/svelte';
import ColorPicker from '../src/lib/components/ColorPicker.svelte';
import RegionPicker from '../src/lib/components/RegionPicker.svelte';
import {
	installCanvasStub,
	installPointerCaptureStub,
	installTolerantStyleAttrStub,
	readyPickerModal,
	uninstallTolerantStyleAttrStub,
	type FakeCanvasContext,
} from './helpers/test-utils';

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
	installPointerCaptureStub();
	installTolerantStyleAttrStub();
});

afterEach(() => {
	uninstallTolerantStyleAttrStub();
});

describe('ColorPicker', () => {
	it('renders default value and tolerance; valid value has no invalid class', () => {
		render(ColorPicker);
		const input = screen.getByPlaceholderText('#ff0000') as HTMLInputElement;
		expect(input.value).toBe('#ff0000');
		expect(input).not.toHaveClass('invalid');
		expect(screen.getByText('10')).toBeInTheDocument(); // default tolerance
	});

	it('invalid color adds invalid class and preview falls back to black; restores after valid input', async () => {
		const { container } = render(ColorPicker);
		const input = screen.getByPlaceholderText('#ff0000');
		const preview = container.querySelector('.color-preview') as HTMLDivElement;

		await fireEvent.input(input, { target: { value: 'zzz' } });
		expect(input).toHaveClass('invalid');
		// jsdom normalizes style to rgb() serialization
		expect(preview.style.backgroundColor).toBe('rgb(0, 0, 0)');

		await fireEvent.input(input, { target: { value: '#00ff00' } });
		expect(input).not.toHaveClass('invalid');
		expect(preview.style.backgroundColor).toBe('rgb(0, 255, 0)');
	});

	it('tolerance slider updates value; non-numeric falls back to 0', async () => {
		render(ColorPicker);
		const range = screen.getByRole('slider');
		await fireEvent.input(range, { target: { value: '35' } });
		expect(screen.getByText('35')).toBeInTheDocument();

		// range input sanitizes an invalid value to 50; build target manually to trigger the parseInt NaN → 0 branch
		const event = new window.Event('input', { bubbles: true });
		Object.defineProperty(event, 'target', { value: { value: 'abc' }, configurable: true });
		await fireEvent(range, event);
		expect(screen.getByText('0')).toBeInTheDocument();
	});

	it('pick color button opens the screenshot modal; Esc closes it', async () => {
		installCanvasStub();
		render(ColorPicker);
		await fireEvent.click(screen.getByRole('button', { name: '取色' })); // i18n-keep
		expect(await screen.findByRole('dialog')).toBeInTheDocument();

		await fireEvent.keyDown(window, { key: 'Escape' });
		expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
	});

	it('full color pick flow: clicking the screenshot picks a color, writes it back to the input and closes the modal', async () => {
		// getImageData returns #10ff00
		const contexts: FakeCanvasContext[] = installCanvasStub((_x, _y, w, h) => {
			const data = new Uint8ClampedArray(w * h * 4);
			data[0] = 16;
			data[1] = 255;
			return { data, width: w, height: h };
		});
		expect(contexts).toHaveLength(0); // lazily created
		render(ColorPicker);
		await fireEvent.click(screen.getByRole('button', { name: '取色' })); // i18n-keep
		await readyPickerModal();

		const surface = screen.getByRole('img', { name: '屏幕截图，点击拾取颜色' }); // i18n-keep
		await fireEvent.pointerDown(surface, { clientX: 12.8, clientY: 7.2, pointerId: 1 });
		await fireEvent.click(await screen.findByRole('button', { name: '确定' })); // i18n-keep

		const input = screen.getByPlaceholderText('#ff0000') as HTMLInputElement;
		expect(input.value).toBe('#10ff00');
		expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
	});
});

describe('RegionPicker', () => {
	it('renders four coordinate inputs', () => {
		render(RegionPicker);
		expect(screen.getByLabelText('X')).toHaveValue(0);
		expect(screen.getByLabelText('Y')).toHaveValue(0);
		expect(screen.getByLabelText('W')).toHaveValue(0);
		expect(screen.getByLabelText('H')).toHaveValue(0);
	});

	it('input updates coordinates; non-numeric falls back to 0', async () => {
		render(RegionPicker);
		const x = screen.getByLabelText('X');
		const h = screen.getByLabelText('H');

		await fireEvent.input(x, { target: { value: '120' } });
		expect(screen.getByLabelText('X')).toHaveValue(120);

		await fireEvent.input(h, { target: { value: '48' } });
		expect(screen.getByLabelText('H')).toHaveValue(48);

		await fireEvent.input(x, { target: { value: 'abc' } });
		expect(screen.getByLabelText('X')).toHaveValue(0);
	});

	it('pick region button opens the screenshot modal; Esc closes it', async () => {
		installCanvasStub();
		render(RegionPicker);
		await fireEvent.click(screen.getByRole('button', { name: '拾取' })); // i18n-keep
		expect(await screen.findByRole('dialog')).toBeInTheDocument();

		await fireEvent.keyDown(window, { key: 'Escape' });
		expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
	});

	it('full region pick flow: drag-confirm writes back all four fields', async () => {
		installCanvasStub();
		render(RegionPicker);
		await fireEvent.click(screen.getByRole('button', { name: '拾取' })); // i18n-keep
		await readyPickerModal();

		const surface = screen.getByRole('img', { name: '屏幕截图，拖拽选择区域' }); // i18n-keep
		// container 128x72 maps to 1280x720: drag out a 100x50 region in image pixels
		await fireEvent.pointerDown(surface, { clientX: 10, clientY: 5, pointerId: 1 });
		await fireEvent.pointerMove(surface, { clientX: 20, clientY: 10, pointerId: 1 });
		await fireEvent.pointerUp(surface, { pointerId: 1 });
		await fireEvent.click(await screen.findByRole('button', { name: '确定' })); // i18n-keep

		expect(screen.getByLabelText('X')).toHaveValue(100);
		expect(screen.getByLabelText('Y')).toHaveValue(50);
		expect(screen.getByLabelText('W')).toHaveValue(100);
		expect(screen.getByLabelText('H')).toHaveValue(50);
		expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
	});
});
