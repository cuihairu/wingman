import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';

/**
 * Updates page invoke mode: enabled-state rendering, new version found (event re-inject path),
 * clicking check/download invokes the matching Tauri commands and backfills status.
 * Dev mode (offline / not-enabled notices) is covered in updates-page.
 * Same as the other invoke-mode files: reset the whole module registry, then dynamically
 * load every dependency (including @testing-library/svelte, avoiding a duplicate svelte
 * runtime that would cause effect_orphan).
 */

type Handler = (cmd: string, args?: Record<string, unknown>) => unknown;

type Rtl = typeof import('@testing-library/svelte');

const EMPTY_CANDIDATE = {
	version: '', url: '', sha256: '', size: 0, notes: '', mandatory: false, fileName: '',
};

function status(overrides: Record<string, unknown> = {}): Record<string, unknown> {
	return {
		enabled: true,
		available: false,
		downloading: false,
		downloaded: false,
		localVersion: '0.1.2',
		candidate: { ...EMPTY_CANDIDATE },
		downloadPath: '',
		lastCheckMs: 0,
		lastError: '',
		...overrides,
	};
}

let rtl: Rtl;
let get: typeof import('svelte/store').get;

async function setup(handler: Handler) {
	vi.resetModules();
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	(window as any).__TAURI_INVOKE__ = vi.fn(handler);
	const [testingLib, svelteStore, pageMod, connectionMod, updatesMod, logsMod] = await Promise.all([
		import('@testing-library/svelte'),
		import('svelte/store'),
		import('../src/routes/updates/+page.svelte'),
		import('$lib/stores/connection'),
		import('$lib/stores/updates'),
		import('$lib/stores/logs'),
	]);
	rtl = testingLib as unknown as Rtl;
	get = svelteStore.get;
	await connectionMod.connection.connect();
	return {
		Page: pageMod.default as any,
		connection: connectionMod.connection,
		updates: updatesMod.updates,
		logs: logsMod.logs,
	};
}

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
});

afterEach(() => {
	rtl?.cleanup();
	vi.restoreAllMocks();
	delete (window as any).__TAURI_INVOKE__;
});

describe('updates page (invoke mode)', () => {
	it('enabled: renders metric cards and up-to-date state', async () => {
		const { Page, connection } = await setup((cmd) => {
			if (cmd === 'get_update_status') return status({});
			return { started: false, status: status({}) };
		});
		try {
			rtl.render(Page);
			await rtl.waitFor(() => {
				// status badge, "status" metric card and banner share the same text
				expect(rtl.screen.getAllByText('已是最新版本').length).toBe(3); // i18n-keep: src-rendered label
			});
			expect(rtl.screen.getByText('更新状态')).toBeInTheDocument(); // i18n-keep: src-rendered heading
			expect(rtl.screen.getByText('当前版本')).toBeInTheDocument(); // i18n-keep: src-rendered label
			expect(rtl.screen.getByText('0.1.2')).toBeInTheDocument();
			expect(rtl.screen.getByRole('button', { name: '检查更新' })).toBeInTheDocument(); // i18n-keep: src-rendered button
		} finally {
			await connection.disconnect();
		}
	});

	it('after a new version is found (event re-inject) a download can be triggered', async () => {
		const { Page, connection, updates } = await setup((cmd) => {
			if (cmd === 'get_update_status') return status({});
			return { started: false, status: status({}) };
		});
		try {
			rtl.render(Page);
			await rtl.waitFor(() => {
				expect(rtl.screen.getAllByText('已是最新版本').length).toBe(3); // i18n-keep: src-rendered label
			});
			updates.applyStatus(
				status({
					available: true,
					candidate: { ...EMPTY_CANDIDATE, version: '0.2.0', fileName: 'wingman-0.2.0-setup.exe' },
				})
			);
			await rtl.waitFor(() => {
				expect(rtl.screen.getByText('发现新版本 0.2.0')).toBeInTheDocument(); // i18n-keep: src-rendered banner
			});
			expect(rtl.screen.getAllByText('0.2.0').length).toBeGreaterThan(0);
			expect(rtl.screen.getByRole('button', { name: '下载更新' })).toBeInTheDocument(); // i18n-keep: src-rendered button
		} finally {
			await connection.disconnect();
		}
	});

	it('clicking check invokes check_update and logs', async () => {
		const { Page, connection, logs } = await setup((cmd) => {
			if (cmd === 'get_update_status') return status({});
			if (cmd === 'check_update') return { started: true, status: status({}) };
			return { started: false, status: status({}) };
		});
		try {
			rtl.render(Page);
			await rtl.waitFor(() => {
				expect(rtl.screen.getAllByText('已是最新版本').length).toBe(3); // i18n-keep: src-rendered label
			});
			await rtl.fireEvent.click(rtl.screen.getByRole('button', { name: '检查更新' })); // i18n-keep: src-rendered button
			const calls = ((window as any).__TAURI_INVOKE__ as ReturnType<typeof vi.fn>).mock.calls;
			expect(calls.some((c: unknown[]) => c[0] === 'check_update')).toBe(true);
			expect(get(logs).some(e => e.message.includes('正在检查更新'))).toBe(true); // i18n-keep: src log message
		} finally {
			await connection.disconnect();
		}
	});

	it('clicking download invokes download_update and shows downloading', async () => {
		const { Page, connection, updates } = await setup((cmd) => {
			if (cmd === 'get_update_status') return status({});
			if (cmd === 'download_update') return { started: true, status: status({ downloading: true }) };
			return { started: false, status: status({}) };
		});
		try {
			rtl.render(Page);
			await rtl.waitFor(() => {
				expect(rtl.screen.getAllByText('已是最新版本').length).toBe(3); // i18n-keep: src-rendered label
			});
			updates.applyStatus(
				status({
					available: true,
					candidate: { ...EMPTY_CANDIDATE, version: '0.2.0', fileName: 'wingman-0.2.0-setup.exe' },
				})
			);
			await rtl.waitFor(() => {
				expect(rtl.screen.getByRole('button', { name: '下载更新' })).toBeInTheDocument(); // i18n-keep: src-rendered button
			});
			await rtl.fireEvent.click(rtl.screen.getByRole('button', { name: '下载更新' })); // i18n-keep: src-rendered button
			const calls = ((window as any).__TAURI_INVOKE__ as ReturnType<typeof vi.fn>).mock.calls;
			expect(calls.some((c: unknown[]) => c[0] === 'download_update')).toBe(true);
			await rtl.waitFor(() => {
				// status badge and "status" metric card share the same text
				expect(rtl.screen.getAllByText('正在下载更新').length).toBe(2); // i18n-keep: src-rendered label
				expect(rtl.screen.getByRole('button', { name: '下载中…' })).toBeDisabled(); // i18n-keep: src-rendered button
			});
		} finally {
			await connection.disconnect();
		}
	});
});
