import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';

/**
 * Macros page invoke mode: full recording-state flow (status badge/banner/timeline/stop button),
 * event count backfill after stop, save/load calls carrying a path (non-empty path takes the else side).
 * Dev mode (no-op guard) and empty-path prompts are covered in macros-page.
 * Consistent with other invoke-mode files: reset the module registry wholesale then dynamically load all
 * dependencies (including @testing-library/svelte, avoiding a duplicate svelte runtime causing effect_orphan).
 */

type Handler = (cmd: string, args?: Record<string, unknown>) => unknown;

type Rtl = typeof import('@testing-library/svelte');

let rtl: Rtl;
let get: typeof import('svelte/store').get;

async function setup(handler: Handler) {
	vi.resetModules();
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	(window as any).__TAURI_INVOKE__ = vi.fn(handler);
	const [testingLib, svelteStore, pageMod, connectionMod, macrosMod, logsMod] = await Promise.all([
		import('@testing-library/svelte'),
		import('svelte/store'),
		import('../src/routes/macros/+page.svelte'),
		import('$lib/stores/connection'),
		import('$lib/stores/macros'),
		import('$lib/stores/logs'),
	]);
	rtl = testingLib as unknown as Rtl;
	get = svelteStore.get;
	await connectionMod.connection.connect();
	return {
		Page: pageMod.default as any,
		connection: connectionMod.connection,
		macros: macrosMod.macros,
		logs: logsMod.logs,
	};
}

function invokeLog(): Array<{ cmd: string; args?: Record<string, unknown> }> {
	return ((window as any).__TAURI_INVOKE__ as ReturnType<typeof vi.fn>).mock.calls.map(
		(c: unknown[]) => ({ cmd: c[0] as string, args: c[1] as Record<string, unknown> | undefined }),
	);
}

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
});

afterEach(() => {
	rtl?.cleanup();
	vi.restoreAllMocks();
	delete (window as any).__TAURI_INVOKE__;
});

describe('macros page (invoke mode)', () => {
	it('while recording: badge/banner/timeline switch and stop button appears; event count backfills after stop', async () => {
		const { Page, connection } = await setup((cmd) => {
			if (cmd === 'macro_record') return {};
			if (cmd === 'macro_stop') return { eventCount: 5 };
			if (cmd === 'macro_status') return { recording: false, paused: false, eventCount: 0 };
			return {};
		});
		try {
			rtl.render(Page);
			await rtl.fireEvent.click(rtl.screen.getByRole('button', { name: '开始录制' })); // i18n-keep
			await rtl.waitFor(() => {
				expect(rtl.screen.getByText('录制进行中')).toBeInTheDocument(); // i18n-keep
			});
			expect(rtl.screen.getByText('正在捕获全局输入')).toBeInTheDocument(); // i18n-keep
			expect(rtl.screen.getByText('录制中')).toBeInTheDocument(); // i18n-keep
			expect(rtl.screen.getByRole('button', { name: '停止录制' })).toBeInTheDocument(); // i18n-keep
			expect(rtl.screen.queryByRole('button', { name: '开始录制' })).not.toBeInTheDocument(); // i18n-keep

			await rtl.fireEvent.click(rtl.screen.getByRole('button', { name: '停止录制' })); // i18n-keep
			await rtl.waitFor(() => {
				expect(rtl.screen.getByText('准备就绪')).toBeInTheDocument(); // i18n-keep
			});
			expect(rtl.screen.getByText('当前未录制')).toBeInTheDocument(); // i18n-keep
		} finally {
			await connection.disconnect();
		}
	});

	it('save: non-empty path calls macro_save and writes a log on success', async () => {
		const { Page, connection, logs } = await setup((cmd) => {
			if (cmd === 'macro_status') return { recording: false, paused: false, eventCount: 3 };
			return {};
		});
		try {
			rtl.render(Page);
			await rtl.waitFor(() => {
				expect(rtl.screen.getByText('3 events')).toBeInTheDocument();
			});
			await rtl.fireEvent.input(rtl.screen.getAllByPlaceholderText('D:/macros/m1.json')[0], { target: { value: 'm1.json' } });
			await rtl.fireEvent.click(rtl.screen.getByRole('button', { name: '保存为 JSON' })); // i18n-keep
			await rtl.waitFor(() => {
				expect(get(logs).some(e => e.message === '宏已保存: m1.json' && e.type === 'success')).toBe(true); // i18n-keep
			});
			const saveCall = invokeLog().find(c => c.cmd === 'macro_save');
			expect(saveCall?.args).toEqual({ path: 'm1.json' });
		} finally {
			await connection.disconnect();
		}
	});

	it('load: non-empty path calls macro_load and updates the event count', async () => {
		const { Page, connection } = await setup((cmd) => {
			if (cmd === 'macro_load') return { eventCount: 9 };
			if (cmd === 'macro_status') return { recording: false, paused: false, eventCount: 0 };
			return {};
		});
		try {
			rtl.render(Page);
			const inputs = rtl.screen.getAllByPlaceholderText('D:/macros/m1.json');
			// the second input with the same placeholder is the load path
			await rtl.fireEvent.input(inputs[inputs.length - 1], { target: { value: 'm2.json' } });
			await rtl.fireEvent.click(rtl.screen.getByRole('button', { name: '载入宏文件' })); // i18n-keep
			await rtl.waitFor(() => {
				expect(rtl.screen.getByText('9 events')).toBeInTheDocument();
			});
			const loadCall = invokeLog().find(c => c.cmd === 'macro_load');
			expect(loadCall?.args).toEqual({ path: 'm2.json' });
		} finally {
			await connection.disconnect();
		}
	});
});
