import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';

/**
 * Screen preview page (invoke mode): monitor list/selection, screenshot failure error panel, stale-monitor reset.
 * The screen store captures __TAURI_INVOKE__ at module evaluation time, so everything is reloaded dynamically after a wholesale resetModules.
 */

type Rtl = typeof import('@testing-library/svelte');

let rtl: Rtl;
let get: typeof import('svelte/store').get;

interface Fresh {
	connection: import('$lib/stores/connection')['connection'];
	logs: import('$lib/stores/logs')['logs'];
	screenStore: import('$lib/stores/screen')['screen'];
	render: Rtl['render'];
	screen: Rtl['screen'];
	fireEvent: Rtl['fireEvent'];
	waitFor: Rtl['waitFor'];
	Page: any;
}

let freshRef: Fresh | null = null;

async function fresh(handler: (cmd: string, args?: Record<string, unknown>) => unknown): Promise<Fresh> {
	vi.resetModules();
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	(window as any).__TAURI_INVOKE__ = vi.fn(handler);
	const [connectionMod, logsMod, screenMod, svelteStore, testingLib, pageMod] = await Promise.all([
		import('$lib/stores/connection'),
		import('$lib/stores/logs'),
		import('$lib/stores/screen'),
		import('svelte/store'),
		import('@testing-library/svelte'),
		import('../src/routes/screen/+page.svelte'),
	]);
	rtl = testingLib as unknown as Rtl;
	get = svelteStore.get;
	freshRef = {
		connection: connectionMod.connection,
		logs: logsMod.logs,
		screenStore: screenMod.screen,
		render: rtl.render,
		screen: rtl.screen,
		fireEvent: rtl.fireEvent,
		waitFor: rtl.waitFor,
		Page: pageMod.default as any,
	};
	return freshRef;
}

function makeShot(width = 800, height = 600) {
	return {
		image: 'data:image/png;base64,shot',
		width,
		height,
		region: { x: 0, y: 0, width, height },
		timestamp: Date.now(),
	};
}

const MONITORS = [
	{ id: 1, name: '主屏', isPrimary: true, bounds: { x: 0, y: 0, width: 1920, height: 1080 } }, // i18n-keep
	{ id: 2, name: '副屏', isPrimary: false, bounds: { x: 1920, y: 0, width: 1280, height: 720 } }, // i18n-keep
];

beforeEach(() => {
	(window as any).HTMLCanvasElement.prototype.getContext = vi.fn(() => null);
	delete (window as any).__TAURI_INVOKE__;
});

afterEach(() => {
	rtl?.cleanup();
	freshRef = null;
	delete (window as any).__TAURI_INVOKE__;
});

describe('screen preview page (invoke mode)', () => {
	it('the monitor list renders dropdown options; screenshots carry displayId after selection', async () => {
		const shots: Array<Record<string, unknown> | undefined>[] = [];
		const args: Array<Record<string, unknown>> = [];
		let currentDisplay: number | null = null;
		const { screenStore, render, screen, fireEvent, waitFor, Page } = await fresh((cmd, a) => {
			if (cmd === 'capture_screenshot') {
				args.push(a as Record<string, unknown>);
				currentDisplay = (a as any)?.displayId ?? null;
				return makeShot();
			}
			if (cmd === 'list_monitors') return MONITORS;
			return {};
		});

		render(Page);
		await waitFor(() => {
			expect(screen.getByText(/2 个/)).toBeInTheDocument(); // i18n-keep
		});
		// initial selectedDisplayId=null selects "Primary Monitor"; option text: name + primary badge + resolution
		const select = screen.getByDisplayValue('主显示器') as HTMLSelectElement; // i18n-keep
		const optionTexts = [...select.options].map(o => o.textContent?.trim().replace(/\s+/g, ' '));
		expect(optionTexts[0]).toBe('主显示器'); // i18n-keep
		expect(optionTexts[1]).toBe('主屏 （主） · 1920x1080'); // i18n-keep
		expect(optionTexts[2]).toBe('副屏 · 1280x720'); // i18n-keep

		// switch to the secondary display (id=2) and the screenshot args carry displayId=2 on explicit refresh
		await fireEvent.change(select, { target: { value: '2' } });
		await fireEvent.click(screen.getByRole('button', { name: '刷新截图' })); // i18n-keep
		await waitFor(() => {
			expect(args.some(a => a.displayId === 2)).toBe(true);
		});
		expect(currentDisplay).toBe(2);
		expect(screenStore).toBeTruthy();
	});

	it('a screenshot failure shows the error panel and writes a failure log; a retry recovers', async () => {
		let fail = true;
		const { logs, render, screen, fireEvent, waitFor, Page } = await fresh((cmd) => {
			if (cmd === 'capture_screenshot') {
				if (fail) throw new Error('display server gone');
				return makeShot();
			}
			if (cmd === 'list_monitors') return [];
			return {};
		});

		render(Page);
		await waitFor(() => {
			expect(screen.getByText('display server gone')).toBeInTheDocument();
		});
		// the retry button in the error panel (the initial auto capture goes through capture() with no log; clicking retry calls capture(true))
		await fireEvent.click(screen.getByRole('button', { name: '重试' })); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'error' && e.message === '屏幕预览刷新失败: display server gone')).toBe(true); // i18n-keep
		});

		fail = false;
		await fireEvent.click(screen.getByRole('button', { name: '重试' })); // i18n-keep
		await waitFor(() => {
			expect(screen.getByRole('img', { name: '屏幕截图' })).toBeInTheDocument(); // i18n-keep
		});
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'success' && e.message === '已刷新屏幕预览: 800x600')).toBe(true); // i18n-keep
		});
	});

	it('resets back to the primary monitor when the selected monitor disappears from the list', async () => {
		let monitors = [...MONITORS];
		const { render, screen, fireEvent, waitFor, Page } = await fresh((cmd, a) => {
			if (cmd === 'capture_screenshot') return makeShot();
			if (cmd === 'list_monitors') return monitors;
			return {};
		});

		render(Page);
		await waitFor(() => {
			expect(screen.getByText(/2 个/)).toBeInTheDocument(); // i18n-keep
		});
		const select = screen.getByDisplayValue('主显示器') as HTMLSelectElement; // i18n-keep
		await fireEvent.change(select, { target: { value: '2' } });

		// secondary display unplugged: only the primary remains, so listMonitors validation resets the stale selectedDisplayId to null (Primary Monitor)
		monitors = [MONITORS[0]];
		await fireEvent.click(screen.getByRole('button', { name: '刷新截图' })); // i18n-keep
		await waitFor(() => {
			const s = screen.getByDisplayValue('主显示器') as HTMLSelectElement; // i18n-keep
			expect([...s.options].some(o => o.value === '2')).toBe(false);
		});
	});

	it('shows an error hint when list_monitors fails', async () => {
		const { render, screen, waitFor, Page } = await fresh((cmd) => {
			if (cmd === 'capture_screenshot') return makeShot();
			if (cmd === 'list_monitors') throw new Error('xrandr missing');
			return {};
		});
		render(Page);
		await waitFor(() => {
			expect(screen.getByText(/xrandr missing/)).toBeInTheDocument();
		});
	});

	it('falls back to "Display id" when a monitor has no name and is not primary', async () => {
		const { render, screen, waitFor, Page } = await fresh((cmd) => {
			if (cmd === 'capture_screenshot') return makeShot();
			if (cmd === 'list_monitors') {
				return [
					{ id: 1, name: '主屏', isPrimary: true, bounds: { x: 0, y: 0, width: 1920, height: 1080 } }, // i18n-keep
					{ id: 3, name: '', isPrimary: false, bounds: { x: 0, y: 0, width: 1024, height: 768 } },
				];
			}
			return {};
		});
		render(Page);
		await waitFor(() => {
			const select = screen.getByDisplayValue('主显示器') as HTMLSelectElement; // i18n-keep
			const option = [...select.options].map(o => o.textContent?.trim().replace(/\s+/g, ' '));
			expect(option).toContain('显示器 3 · 1024x768'); // i18n-keep
		});
	});

	it('takes error messages in string form when screenshot and monitor enumeration throw non-Error objects', async () => {
		const { render, screen, waitFor, Page } = await fresh((cmd) => {
			if (cmd === 'capture_screenshot') throw 'display raw failure';
			if (cmd === 'list_monitors') throw 'monitor raw failure';
			return {};
		});
		render(Page);
		await waitFor(() => {
			expect(screen.getByText('display raw failure')).toBeInTheDocument();
			expect(screen.getByText(/monitor raw failure/)).toBeInTheDocument();
		});
	});

	it('the main button switches to "Refreshing" while a retry is in flight', async () => {
		let release!: (v: unknown) => void;
		const gate = new Promise(r => { release = r; });
		let fail = true;
		const { render, screen, fireEvent, waitFor, Page } = await fresh((cmd) => {
			if (cmd === 'capture_screenshot') {
				if (fail) throw new Error('first boom');
				return gate;
			}
			if (cmd === 'list_monitors') return [];
			return {};
		});
		render(Page);
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '重试' })).toBeInTheDocument(); // i18n-keep
		});

		// retry pending, so loading=true: error panel clears and the main button becomes "Refreshing"
		fail = false;
		await fireEvent.click(screen.getByRole('button', { name: '重试' })); // i18n-keep
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '刷新中' })).toBeDisabled(); // i18n-keep
		});
		release(makeShot());
		await waitFor(() => {
			expect(screen.getByRole('img', { name: '屏幕截图' })).toBeInTheDocument(); // i18n-keep
		});
	});
});

describe('screen preview page: monitor.name empty fallback', () => {
	it('a monitor without a name shows "Display N" in the dropdown', async () => {
		const { render, screen, waitFor, Page } = await fresh((cmd) => {
			if (cmd === 'list_monitors') {
				return [
					{ id: 2, name: '', isPrimary: false, bounds: { x: 0, y: 0, width: 800, height: 600 } },
					{ id: 3, name: 'Dell U2720', isPrimary: true, bounds: { x: 800, y: 0, width: 1920, height: 1080 } },
				];
			}
			if (cmd === 'capture_screenshot') return makeShot();
			return {};
		});

		render(Page);
		await waitFor(() => {
			expect(screen.getByText(/2 个/)).toBeInTheDocument(); // i18n-keep
		});
		const select = screen.getByDisplayValue('主显示器') as HTMLSelectElement; // i18n-keep
		const optionTexts = [...select.options].map(o => o.textContent?.replace(/\s+/g, ' '));
		expect(optionTexts.some(t => t?.includes('显示器 2') && t.includes('800x600'))).toBe(true); // i18n-keep
		expect(optionTexts.some(t => t?.includes('Dell U2720') && t.includes('（主）'))).toBe(true); // i18n-keep
	});
});
