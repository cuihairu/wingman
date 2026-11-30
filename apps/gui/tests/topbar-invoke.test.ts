import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';

/**
 * TopBar in invoke mode requires resetting the whole module registry (connection captures
 * __TAURI_INVOKE__ at module evaluation, and the component must share one Svelte runtime with the stores),
 * so every dependency in this file (including @testing-library/svelte) is loaded dynamically after resetModules.
 */

type Rtl = typeof import('@testing-library/svelte');

let rtl: Rtl;
let get: typeof import('svelte/store').get;

interface Fresh {
	connection: import('$lib/stores/connection')['connection'];
	logs: import('$lib/stores/logs')['logs'];
	render: Rtl['render'];
	screen: Rtl['screen'];
	fireEvent: Rtl['fireEvent'];
	waitFor: Rtl['waitFor'];
	TopBar: Rtl extends { render: (c: infer C, o?: any) => any } ? C : never;
}

async function fresh(handler: (cmd: string, args?: Record<string, unknown>) => unknown): Promise<Fresh> {
	vi.resetModules();
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
	(window as any).__TAURI_INVOKE__ = vi.fn(handler);
	const [connectionMod, logsMod, svelteStore, testingLib, topBarMod] = await Promise.all([
		import('$lib/stores/connection'),
		import('$lib/stores/logs'),
		import('svelte/store'),
		import('@testing-library/svelte'),
		import('../src/lib/components/layout/TopBar.svelte'),
	]);
	rtl = testingLib as unknown as Rtl;
	get = svelteStore.get;
	return {
		connection: connectionMod.connection,
		logs: logsMod.logs,
		render: rtl.render,
		screen: rtl.screen,
		fireEvent: rtl.fireEvent,
		waitFor: rtl.waitFor,
		TopBar: topBarMod.default as any,
	};
}

beforeEach(() => {
	delete (window as any).__TAURI_INVOKE__;
	delete (window as any).__TAURI_INTERNALS__;
});

afterEach(() => {
	// the freshly imported RTL instance is not covered by setup.ts auto-cleanup, so unmount manually
	rtl?.cleanup();
	delete (window as any).__TAURI_INVOKE__;
	delete (window as any).__TAURI_INTERNALS__;
});

function statusPayload(extra: Record<string, unknown> = {}) {
	return { server: 'wingman', version: '1.2.3', uptime: 1, running_scripts: 0, paused: false, ...extra };
}

describe('TopBar (invoke mode)', () => {
	it('shows the error state on connection failure and retries successfully from the status button', async () => {
		let fail = true;
		const { connection, logs, render, screen, fireEvent, waitFor, TopBar } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') {
				if (fail) throw new Error('dial tcp: refused');
				return {};
			}
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'e' };
			if (cmd === 'get_system_status') return statusPayload();
			return {};
		});
		await expect(connection.connect()).rejects.toThrow('dial tcp: refused');

		render(TopBar);
		expect(screen.getByText('连接错误')).toBeInTheDocument(); // i18n-keep
		expect(document.querySelector('.status-dot.error')).toBeInTheDocument();

		fail = false;
		fireEvent.click(screen.getByText('连接错误')); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'success' && e.message === '已重新连接到本地 runtime IPC')).toBe(true); // i18n-keep
		});
		expect(get(connection).ipc.state).toBe('connected');
		await waitFor(() => {
			expect(screen.getByText('已连接')).toBeInTheDocument(); // i18n-keep
		});
	});

	it('shows the reconnecting attempt count and hint; retry restores the connection', async () => {
		let fail = false;
		const { connection, render, screen, fireEvent, waitFor, TopBar } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') return {};
			if (cmd === 'get_ipc_state') return { connected: true, endpoint: 'e' };
			if (cmd === 'get_system_status') {
				if (fail) throw new Error('timeout');
				return statusPayload();
			}
			return {};
		});
		await connection.connect();
		fail = true;
		await connection.refresh(); // heartbeat failure -> reconnecting, attempts=1

		render(TopBar);
		expect(screen.getByText('重连中 (1)')).toBeInTheDocument(); // i18n-keep
		const statusBtn = screen.getByText(/重连中/).closest('button')!; // i18n-keep
		expect(statusBtn.getAttribute('title')).toContain('第 1 次重连（指数退避）'); // i18n-keep

		fail = false;
		fireEvent.click(statusBtn);
		await waitFor(() => {
			expect(get(connection).ipc.state).toBe('connected');
		});
	});

	it('logs an error when the retry fails', async () => {
		const { connection, logs, render, screen, fireEvent, waitFor, TopBar } = await fresh((cmd) => {
			if (cmd === 'connect_ipc') throw new Error('down');
			return {};
		});
		await expect(connection.connect()).rejects.toThrow('down');

		render(TopBar);
		fireEvent.click(screen.getByText('连接错误')); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'error' && e.message.includes('重连失败'))).toBe(true); // i18n-keep
		});
	});
});
