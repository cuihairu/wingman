import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import { get } from 'svelte/store';
import Page from '../src/routes/settings/+page.svelte';
import { logs } from '$lib/stores/logs';
import { connection } from '$lib/stores/connection';

/**
 * Settings page: remote registration config section (GUI entry point for config.getRemote / config.setRemote).
 * Frontend validation + Tauri command calls + status messages.
 */

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	localStorage.removeItem('wingman-settings');
	logs.clear();
	await connection.disconnect();
});

afterEach(() => {
	vi.restoreAllMocks();
});

function remoteInputs(): HTMLInputElement[] {
	// Page input order: 0 IPC endpoint / 1 Orchestrator / 2 server address / 3 port / 4 token;
	// bind:value listens for input events, so type with fireEvent.input instead of change
	const inputs = document.querySelectorAll<HTMLInputElement>('input.form-input');
	return [inputs[2], inputs[3], inputs[4]];
}

function remoteCheckbox(): HTMLInputElement {
	const checkbox = document.querySelector<HTMLInputElement>('input[type="checkbox"]');
	if (!checkbox) throw new Error('challenge checkbox not rendered');
	return checkbox;
}

function installInvoke(handler: (cmd: string, args?: Record<string, unknown>) => unknown) {
	(window as any).__TAURI_INVOKE__ = vi.fn(handler);
}

describe('Settings page: remote registration config section', () => {
	it('renders three inputs, read and save buttons, and no status message by default', () => {
		render(Page);
		expect(screen.getByText('远程注册配置')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('Server 地址')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('端口')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('注册令牌（A3-P1）')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByRole('button', { name: '读取当前配置' })).toBeEnabled(); // i18n-keep
		expect(screen.getByRole('button', { name: '保存并应用' })).toBeEnabled(); // i18n-keep
		expect(screen.getByRole('button', { name: '显示' })).toBeInTheDocument(); // i18n-keep
		expect(screen.queryByText(/读取失败|已读取|保存失败|已应用/)).not.toBeInTheDocument(); // i18n-keep
	});

	it('reports IPC not connected on both read and save when disconnected', async () => {
		render(Page);
		await fireEvent.click(screen.getByRole('button', { name: '读取当前配置' })); // i18n-keep
		expect(await screen.findByText('读取失败: 本地 IPC 未连接')).toBeInTheDocument(); // i18n-keep
		await fireEvent.click(screen.getByRole('button', { name: '保存并应用' })); // i18n-keep
		expect(screen.getByText('保存失败: 本地 IPC 未连接')).toBeInTheDocument(); // i18n-keep
	});

	it('skips the invoke call on an empty address or a non-integer port', async () => {
		const invoke = vi.fn();
		installInvoke(invoke);
		render(Page);
		const [serverIp, serverPort] = remoteInputs();

		await fireEvent.click(screen.getByRole('button', { name: '保存并应用' })); // i18n-keep
		expect(screen.getByText('Server 地址不能为空')).toBeInTheDocument(); // i18n-keep

		await fireEvent.input(serverIp, { target: { value: '10.0.0.8' } });
		await fireEvent.input(serverPort, { target: { value: '0' } });
		await fireEvent.click(screen.getByRole('button', { name: '保存并应用' })); // i18n-keep
		expect(screen.getByText('端口必须为 1-65535 的整数')).toBeInTheDocument(); // i18n-keep

		expect(invoke).not.toHaveBeenCalled();
	});

	it('fills the fields from the read result and shows success', async () => {
		installInvoke((cmd) => {
			if (cmd === 'get_remote_config') {
				return {
					serverIp: '192.168.1.10',
					serverPort: 9527,
					registerToken: 'tok-123',
					challengeAuth: true,
				};
			}
			throw new Error('unexpected ' + cmd);
		});
		render(Page);
		await fireEvent.click(screen.getByRole('button', { name: '读取当前配置' })); // i18n-keep

		await waitFor(() => {
			expect(screen.getByText('已读取 runtime 当前生效的远程配置')).toBeInTheDocument(); // i18n-keep
		});
		const [serverIp, serverPort, token] = remoteInputs();
		expect(serverIp.value).toBe('192.168.1.10');
		expect(serverPort.value).toBe('9527');
		expect(token.value).toBe('tok-123');
		expect(token).toHaveAttribute('type', 'password');
		expect(remoteCheckbox()).toBeChecked();
	});

	it('calls set_remote_config on save, refreshes from the response, and writes a log', async () => {
		const invoke = vi.fn((cmd: string, args?: Record<string, unknown>) => {
			if (cmd === 'set_remote_config') {
				expect(args).toEqual({
					serverIp: '10.0.0.8',
					serverPort: 9527,
					registerToken: 'new-tok',
					challengeAuth: true,
				});
				return {
					serverIp: '10.0.0.8',
					serverPort: 9527,
					registerToken: 'new-tok',
					challengeAuth: true,
				};
			}
			throw new Error('unexpected ' + cmd);
		});
		installInvoke(invoke);
		render(Page);
		const [serverIp, serverPort, token] = remoteInputs();
		await fireEvent.input(serverIp, { target: { value: ' 10.0.0.8 ' } });
		await fireEvent.input(serverPort, { target: { value: '9527' } });
		await fireEvent.input(token, { target: { value: 'new-tok' } });
		await fireEvent.click(remoteCheckbox());

		await fireEvent.click(screen.getByRole('button', { name: '保存并应用' })); // i18n-keep
		await waitFor(() => {
			expect(screen.getByText('已应用并写回 runtime 配置文件')).toBeInTheDocument(); // i18n-keep
		});
		expect(get(logs).map(e => e.message)).toContain('远程注册配置已更新: 10.0.0.8:9527'); // i18n-keep
		// After a successful save, fields refresh from the effective values returned by runtime
		expect(serverIp.value).toBe('10.0.0.8');
		expect(remoteCheckbox()).toBeChecked();
		expect(invoke).toHaveBeenCalledTimes(1);
	});

	it('shows the error and logs it when runtime rejects', async () => {
		// A Tauri command Err(String) rejects as a bare string on the JS side (not an Error instance)
		installInvoke((cmd) => {
			if (cmd === 'set_remote_config') return Promise.reject('serverPort out of range (1-65535)');
			return Promise.reject('unexpected ' + cmd);
		});
		render(Page);
		const [serverIp, serverPort] = remoteInputs();
		await fireEvent.input(serverIp, { target: { value: '10.0.0.8' } });
		await fireEvent.input(serverPort, { target: { value: '80' } });

		await fireEvent.click(screen.getByRole('button', { name: '保存并应用' })); // i18n-keep
		await waitFor(() => {
			expect(screen.getByText('保存失败: serverPort out of range (1-65535)')).toBeInTheDocument(); // i18n-keep
		});
		expect(get(logs).map(e => e.message)).toContain('远程注册配置保存失败: serverPort out of range (1-65535)'); // i18n-keep
	});

	it('toggles token show/hide', async () => {
		installInvoke(() => { throw new Error('unreachable'); });
		render(Page);
		const token = remoteInputs()[2];
		expect(token).toHaveAttribute('type', 'password');
		await fireEvent.click(screen.getByRole('button', { name: '显示' })); // i18n-keep
		expect(token).toHaveAttribute('type', 'text');
		expect(screen.getByRole('button', { name: '隐藏' })).toBeInTheDocument(); // i18n-keep
	});
});

describe('Settings page: runtime error branch when reading remote config', () => {
	it('shows the failure message when invoke rejects after actually being called', async () => {
		installInvoke((cmd) => {
			if (cmd === 'get_remote_config') {
				throw new Error('runtime not ready');
			}
			return {};
		});
		render(Page);
		await fireEvent.click(screen.getByRole('button', { name: '读取当前配置' })); // i18n-keep

		expect(await screen.findByText(/读取失败: (Error: )?runtime not ready/)).toBeInTheDocument(); // i18n-keep
		// On the error path the busy flag must be reset and the button re-enabled
		expect(screen.getByRole('button', { name: '读取当前配置' })).toBeEnabled(); // i18n-keep
	});
});
