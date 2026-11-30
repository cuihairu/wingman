import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';

/**
 * Macros page group 2 (invoke mode): replay-guard while a replay is in flight, clear session and refresh status.
 * See macros-invoke.test.ts for the record/replay/save/load main paths.
 */

let rtl: typeof import('@testing-library/svelte');
let pageMod: { default: any };

async function fresh(handler: (cmd: string, args?: Record<string, unknown>) => unknown) {
	vi.resetModules();
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	(window as any).__TAURI_INVOKE__ = vi.fn(handler);
	const [connectionMod, macrosMod, logsMod, svelteStore, testingLib, page] = await Promise.all([
		import('$lib/stores/connection'),
		import('$lib/stores/macros'),
		import('$lib/stores/logs'),
		import('svelte/store'),
		import('@testing-library/svelte'),
		import('../src/routes/macros/+page.svelte'),
	]);
	rtl = testingLib as typeof import('@testing-library/svelte');
	pageMod = page as { default: any };
	await connectionMod.connection.connect();
	return {
		macros: macrosMod.macros,
		logs: logsMod.logs,
		render: rtl.render,
		screen: rtl.screen,
		fireEvent: rtl.fireEvent,
		waitFor: rtl.waitFor,
		get: svelteStore.get,
	};
}

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
});

afterEach(() => {
	rtl?.cleanup();
	delete (window as any).__TAURI_INVOKE__;
});

describe('Macros page (invoke mode) group 2', () => {
	it('a replay click while playing is blocked by the guard; state resets after completion', async () => {
		let release!: (v: unknown) => void;
		const gate = new Promise(r => { release = r; });
		let plays = 0;
		const { render, screen, fireEvent, waitFor, get } = await fresh((cmd) => {
			if (cmd === 'macro_play') {
				plays++;
				return gate;
			}
			if (cmd === 'macro_status') return { recording: false, eventCount: 2 };
			return {};
		});

		render(pageMod.default);
		const playBtn = screen.getByRole('button', { name: '开始回放' }); // i18n-keep
		await fireEvent.click(playBtn);
		// playing=true: button disabled and label switched to "playing"
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '回放中' })).toBeDisabled(); // i18n-keep
		});
		await fireEvent.click(screen.getByRole('button', { name: '回放中' })); // i18n-keep
		expect(plays).toBe(1);

		release({});
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '开始回放' })).toBeInTheDocument(); // i18n-keep
			expect(screen.getByText('空闲')).toBeInTheDocument(); // i18n-keep
		});
	});

	it('clear session resets the count when the event count is non-zero', async () => {
		let cleared = false;
		const { macros, render, screen, fireEvent, waitFor, get, logs } = await fresh((cmd) => {
			if (cmd === 'macro_status') return { recording: false, eventCount: cleared ? 0 : 5 };
			if (cmd === 'macro_clear') {
				cleared = true;
				return {};
			}
			return {};
		});

		render(pageMod.default);
		// wait for the mount-time macro_status refresh (eventCount=5) to lift the disabled state
		await waitFor(() => {
			expect(get(macros).eventCount).toBe(5);
		});
		const clearBtn = screen.getByRole('button', { name: '清空会话' }); // i18n-keep
		expect(clearBtn).not.toBeDisabled();
		await fireEvent.click(clearBtn);
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'info' && e.message === '已清空录制')).toBe(true); // i18n-keep
		});
		await waitFor(() => {
			expect(get(macros).eventCount).toBe(0);
		});
	});

	it('refresh status button re-fetches the macro status', async () => {
		let count = 3;
		const { macros, render, screen, fireEvent, waitFor, get } = await fresh((cmd) => {
			if (cmd === 'macro_status') return { recording: false, eventCount: count };
			return {};
		});

		render(pageMod.default);
		await waitFor(() => {
			expect(get(macros).eventCount).toBe(3);
		});

		count = 8;
		await fireEvent.click(screen.getByRole('button', { name: '刷新状态' })); // i18n-keep
		await waitFor(() => {
			expect(get(macros).eventCount).toBe(8);
		});
	});
});
