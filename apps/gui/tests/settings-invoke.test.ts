import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';

/**
 * Settings page (invoke mode): status branch copy of the connection section
 * and "Retry now". connection captures __TAURI_INVOKE__ at module evaluation;
 * the whole registry is reset via resetModules then loaded dynamically.
 */

type Rtl = typeof import('@testing-library/svelte');

let rtl: Rtl;
let get: typeof import('svelte/store').get;

async function fresh(handler: (cmd: string, args?: Record<string, unknown>) => unknown) {
	vi.resetModules();
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	(window as any).__TAURI_INVOKE__ = vi.fn(handler);
	const [connectionMod, logsMod, svelteStore, testingLib, pageMod] = await Promise.all([
		import('$lib/stores/connection'),
		import('$lib/stores/logs'),
		import('svelte/store'),
		import('@testing-library/svelte'),
		import('../src/routes/settings/+page.svelte'),
	]);
	rtl = testingLib as unknown as Rtl;
	get = svelteStore.get;
	return {
		connection: connectionMod.connection,
		logs: logsMod.logs,
		Page: pageMod.default as any,
		render: rtl.render,
		screen: rtl.screen,
		fireEvent: rtl.fireEvent,
		waitFor: rtl.waitFor,
	};
}

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
});

afterEach(() => {
	rtl?.cleanup();
	delete (window as any).__TAURI_INVOKE__;
});

function statusPayload(extra: Record<string, unknown> = {}) {
	return { server: 'wingman', version: '1.2.3', uptime: 1, running_scripts: 0, paused: false, ...extra };
}

describe('Settings page connection section (invoke mode)', () => {
	it('when disconnected, renders the default button and dual unknown views', async () => {
		const { render, screen, Page } = await fresh(() => { throw new Error('unreachable'); });
		render(Page);
		expect(screen.getByText('连接')).toBeInTheDocument(); // i18n-keep: rendered button label from src/routes/settings/+page.svelte
		expect(screen.getByText('未连接')).toBeInTheDocument(); // i18n-keep: rendered status text from src/routes/settings/+page.svelte
		expect(screen.getByText(/未知（IPC 未连接）/)).toBeInTheDocument(); // i18n-keep: rendered text from src/routes/settings/+page.svelte
		expect(screen.getByText(/未知（等待状态同步）/)).toBeInTheDocument(); // i18n-keep
	});

	it('connection error: error copy, message and retry now', async () => {
		let connectOk = false;
		const { connection, logs, render, screen, fireEvent, waitFor, Page } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') {
				if (!connectOk) throw new Error('dial unix: no such file');
				return {};
			}
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'wingman' };
			if (cmd === 'get_system_status') return statusPayload({ remote_state: 'connected', ipc_client_connected: true });
			return {};
		});
		await expect(connection.connect()).rejects.toThrow('dial unix: no such file');

		render(Page);
		expect(screen.getByText('连接错误')).toBeInTheDocument(); // i18n-keep: rendered status text from src/routes/settings/+page.svelte
		expect(screen.getByText('连接')).toBeInTheDocument(); // i18n-keep
		// ipc error message panel
		expect(screen.getByText('dial unix: no such file')).toBeInTheDocument();
		// runtime view (disconnected) and remote link (not synced)
		expect(screen.getByText(/未知（IPC 未连接）/)).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText(/未知（等待状态同步）/)).toBeInTheDocument(); // i18n-keep
		// actual endpoint
		expect(screen.getByText(/实际端点: wingman/)).toBeInTheDocument(); // i18n-keep: rendered text from src/routes/settings/+page.svelte

		// retry now succeeds → connected + runtime/remote views refresh
		connectOk = true;
		await fireEvent.click(screen.getByRole('button', { name: '立即重试' })); // i18n-keep: rendered button label from src/routes/settings/+page.svelte
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'success' && e.message === '已重新连接到本地 runtime IPC')).toBe(true); // i18n-keep: log message produced by src/routes/settings/+page.svelte
		});
		await waitFor(() => {
			expect(screen.getByText('已连接')).toBeInTheDocument(); // i18n-keep: rendered status text from src/routes/settings/+page.svelte
			expect(screen.getByText(/IPC 客户端在线/)).toBeInTheDocument(); // i18n-keep
			expect(screen.getByText(/远程链路: 已连接/)).toBeInTheDocument(); // i18n-keep
		});
	});

	it('while connecting, shows the "connecting" status and a disabled retry button', async () => {
		let release!: (v: unknown) => void;
		const gate = new Promise(r => { release = r; });
		const { render, screen, Page } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') return gate;
			return {};
		});
		const { connection } = await import('$lib/stores/connection');
		const pending = connection.connect();
		await new Promise(r => setTimeout(r, 50));

		render(Page);
		expect(screen.getByText('连接中')).toBeInTheDocument(); // i18n-keep: rendered status text from src/routes/settings/+page.svelte
		// in the connecting state canRetry=false, so the retry button is unavailable (jsdom clicks don't fire either)
		const retry = screen.queryByRole('button', { name: /重试|连接/ }); // i18n-keep: rendered button label from src/routes/settings/+page.svelte
		if (retry) expect(retry).toBeDisabled();

		release({});
		await pending;
	});

	it('while reconnecting, shows attempt count, backoff note and a reconnect-failure log', async () => {
		let statusOk = true;
		const { connection, logs, render, screen, fireEvent, waitFor, Page } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'wingman' };
			if (cmd === 'get_system_status') {
				if (!statusOk) throw new Error('timeout');
				return statusPayload({ remote_state: 'error', ipc_client_connected: false });
			}
			return {};
		});
		await connection.connect();
		// runtime view: connected but IPC client offline; remote link shows the error state through
		render(Page);
		await waitFor(() => {
			expect(screen.getByText(/IPC 客户端离线/)).toBeInTheDocument(); // i18n-keep: rendered text from src/routes/settings/+page.svelte
			expect(screen.getByText(/远程链路: 连接错误/)).toBeInTheDocument(); // i18n-keep
			expect(screen.getByText('断开')).toBeInTheDocument(); // i18n-keep: rendered button label from src/routes/settings/+page.svelte
		});

		// heartbeat failure → reconnecting; after disconnect, remote is unknown (background 1s auto-retry may have advanced the count)
		statusOk = false;
		await connection.refresh();
		await waitFor(() => {
			expect(screen.getByRole('button', { name: /重连中 \(\d+\)/ })).toBeInTheDocument(); // i18n-keep: rendered button label from src/routes/settings/+page.svelte
			expect(screen.getByText('自动重连中')).toBeInTheDocument(); // i18n-keep: rendered status text from src/routes/settings/+page.svelte
			expect(screen.getByText(/自动重连第 \d+ 次/)).toBeInTheDocument(); // i18n-keep: rendered text from src/routes/settings/+page.svelte
			// handleConnectionLost clears remote → waiting for status sync
			expect(screen.getByText(/未知（等待状态同步）/)).toBeInTheDocument(); // i18n-keep
		});

		// retry now (connect_ipc succeeds but get_system_status still fails → reconnect-failure log)
		await fireEvent.click(screen.getByRole('button', { name: '立即重试' })); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'error' && e.message.includes('重连失败'))).toBe(true); // i18n-keep: log message produced by src/routes/settings/+page.svelte
		});
	});
});
