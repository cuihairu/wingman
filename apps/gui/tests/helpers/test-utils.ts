import { expect, vi } from 'vitest';
import { screen, fireEvent, waitFor } from '@testing-library/svelte';

/// Make <img> in jsdom behave as "loaded", so component prepareCanvas/draw logic can be triggered
export function makeImgLoaded(img: Element, width = 64, height = 64) {
	Object.defineProperty(img, 'naturalWidth', { value: width, configurable: true });
	Object.defineProperty(img, 'naturalHeight', { value: height, configurable: true });
	Object.defineProperty(img, 'complete', { value: true, configurable: true });
}

/// jsdom's getBoundingClientRect is all zeros; pointer coordinate math needs a manually specified rect
export function stubRect(el: Element, left = 0, top = 0, width = 64, height = 64) {
	(el as any).getBoundingClientRect = () => ({
		left, top, width, height,
		right: left + width, bottom: top + height,
		x: left, y: top,
		toJSON: () => ({}),
	});
}

export interface FakeCanvasContext {
	drawImage: ReturnType<typeof vi.fn>;
	clearRect: ReturnType<typeof vi.fn>;
	strokeRect: ReturnType<typeof vi.fn>;
	putImageData: ReturnType<typeof vi.fn>;
	getImageData: ReturnType<typeof vi.fn> & ((x: number, y: number, w: number, h: number) => { data: Uint8ClampedArray; width: number; height: number });
	createImageData: (w: number, h: number) => { data: Uint8ClampedArray; width: number; height: number };
	imageSmoothingEnabled: boolean;
	strokeStyle: string;
	lineWidth: number;
}

/**
 * Replace HTMLCanvasElement.prototype.getContext with a controllable 2D context stub.
 * Every getContext call creates a new context (components may fetch repeatedly on the same canvas);
 * getImageData can assign a uniform pixel-reading implementation to all contexts (e.g. return a specific color).
 * Returns all created contexts so tests can read/override them.
 */
export function installCanvasStub(getImageData?: (x: number, y: number, w: number, h: number) => { data: Uint8ClampedArray; width: number; height: number }): FakeCanvasContext[] {
	const contexts: FakeCanvasContext[] = [];
	(window as any).HTMLCanvasElement.prototype.getContext = vi.fn(function (this: HTMLCanvasElement) {
		const ctx = {
			drawImage: vi.fn(),
			clearRect: vi.fn(),
			strokeRect: vi.fn(),
			putImageData: vi.fn(),
			getImageData: vi.fn(getImageData ?? ((x: number, y: number, w: number, h: number) => ({
				data: new Uint8ClampedArray(w * h * 4),
				width: w,
				height: h,
			}))),
			createImageData: (w: number, h: number) => ({
				data: new Uint8ClampedArray(w * h * 4),
				width: w,
				height: h,
			}),
			imageSmoothingEnabled: true,
			strokeStyle: '',
			lineWidth: 1,
		};
		contexts.push(ctx as unknown as FakeCanvasContext);
		return ctx;
	});
	return contexts;
}

/// jsdom does not implement setPointerCapture/releasePointerCapture; drag-pick components call them
export function installPointerCaptureStub() {
	(window as any).Element.prototype.setPointerCapture = vi.fn();
	(window as any).Element.prototype.releasePointerCapture = vi.fn();
}

const ORIGINAL_SET_ATTRIBUTE = (window as any).Element.prototype.setAttribute;
const CSS_TEXT_DESC = Object.getOwnPropertyDescriptor(
	(window as any).CSSStyleDeclaration.prototype,
	'cssText'
);
const MODERN_CSS_RE = /\bmin\(|\bmax\(|\bclamp\(/;

/**
 * jsdom's cssstyle cannot parse modern CSS functions like min()/max()/clamp();
 * when Svelte 5 sets inline styles via style.cssText it throws a SyntaxError and aborts rendering.
 * These inline styles are purely visual positioning, so skipping them in tests is fine.
 */
export function installTolerantStyleAttrStub() {
	(window as any).Element.prototype.setAttribute = function setAttribute(name: string, value: unknown) {
		if (name === 'style' && MODERN_CSS_RE.test(String(value))) {
			return;
		}
		return ORIGINAL_SET_ATTRIBUTE.call(this, name, value);
	};
	Object.defineProperty((window as any).CSSStyleDeclaration.prototype, 'cssText', {
		configurable: true,
		get: CSS_TEXT_DESC!.get,
		set(value: string) {
			if (MODERN_CSS_RE.test(String(value))) return;
			CSS_TEXT_DESC!.set!.call(this, value);
		},
	});
}

export function uninstallTolerantStyleAttrStub() {
	(window as any).Element.prototype.setAttribute = ORIGINAL_SET_ATTRIBUTE;
	Object.defineProperty((window as any).CSSStyleDeclaration.prototype, 'cssText', CSS_TEXT_DESC!);
}

/// Install a navigator.clipboard stub (jsdom does not implement it); returns the written text
export function installClipboardStub() {
	const written: string[] = [];
	let nextRead = '';
	Object.defineProperty(navigator, 'clipboard', {
		configurable: true,
		value: {
			writeText: vi.fn(async (text: string) => {
				if ((navigator.clipboard.writeText as any).__reject) throw new Error('clipboard blocked');
				written.push(text);
			}),
			readText: vi.fn(async () => nextRead),
		},
	});
	return {
		written,
		setNextRead(text: string) { nextRead = text; },
		rejectWrites() { (navigator.clipboard.writeText as any).__reject = true; },
	};
}

/// Install URL.createObjectURL/revokeObjectURL stubs (used by the logs export download)
export function installObjectURLStub() {
	const create = vi.fn(() => `blob:mock-${create.mock.calls.length}`);
	const revoke = vi.fn();
	(URL as any).createObjectURL = create;
	(URL as any).revokeObjectURL = revoke;
	return { create, revoke };
}

export const INVOKE_KEY = '__TAURI_INVOKE__';

export function setInvokeMock(handler: (cmd: string, args?: Record<string, unknown>) => unknown) {
	(window as any)[INVOKE_KEY] = vi.fn(handler);
	return (window as any)[INVOKE_KEY] as ReturnType<typeof vi.fn>;
}

export function deleteInvokeMock() {
	delete (window as any)[INVOKE_KEY];
}

/**
 * Wait for ScreenPickerModal (or a component embedding it) to finish rendering the screenshot: mark the <img> as loaded
 * and fire the load event so the component's prepareCanvas enters the ready state.
 * By default the container is 128x72 showing a 1280x720 screenshot (1px container = 10px image coordinates).
 */
export async function readyPickerModal(rectWidth = 128, rectHeight = 72) {
	await waitFor(() => {
		expect(screen.getByRole('img', { name: '屏幕截图' })).toBeInTheDocument(); // i18n-keep
	});
	const img = screen.getByRole('img', { name: '屏幕截图' }) as HTMLImageElement; // i18n-keep
	makeImgLoaded(img, 1280, 720);
	img.decode = () => Promise.resolve();
	stubRect(img, 0, 0, rectWidth, rectHeight);
	await fireEvent.load(img);
	await new Promise(r => setTimeout(r, 0));
	await new Promise(r => setTimeout(r, 0));
	return img;
}
