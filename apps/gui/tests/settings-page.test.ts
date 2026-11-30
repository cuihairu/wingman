import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { render, screen, fireEvent, waitFor, within } from '@testing-library/svelte';
import { get } from 'svelte/store';
import Page from '../src/routes/settings/+page.svelte';
import { connection } from '$lib/stores/connection';
import { settings } from '$lib/stores/settings';
import { profiles, activeProfile } from '$lib/stores/profiles';
import { logs } from '$lib/stores/logs';
import { installClipboardStub } from './helpers/test-utils';

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	localStorage.removeItem('wingman-settings');
	logs.clear();
	await connection.disconnect();
	// Clear the profiles singleton (no set, remove one by one)
	for (const p of get(profiles)) await profiles.remove(p.id);
	profiles.activeId.set('');
});

afterEach(() => {
	vi.restoreAllMocks();
});

function messages(): string[] {
	return get(logs).map(e => e.message);
}

describe('Settings page: connection section', () => {
	it('renders the disconnected default state and connection info', () => {
		const { container } = render(Page);
		expect(screen.getByText('连接设置')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByRole('button', { name: '连接' })).toBeEnabled(); // i18n-keep
		const status = container.querySelector('.ipc-meta strong')!;
		expect(status.textContent).toBe('未连接'); // i18n-keep
		expect(status).toHaveClass('ipc-bad');
		expect(screen.getByText('runtime 视角: 未知（IPC 未连接）')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('远程链路: 未知（等待状态同步）')).toBeInTheDocument(); // i18n-keep
		// No retry-now button outside the error/reconnecting states
		expect(screen.queryByRole('button', { name: '立即重试' })).not.toBeInTheDocument(); // i18n-keep
		// No error message
		expect(container.querySelector('.ipc-error')).toBeNull();
		expect(screen.getByText('暂无配置，点击"新建配置"创建')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('从左侧选择一个配置进行编辑')).toBeInTheDocument(); // i18n-keep
	});

	it('toggles connect and disconnect and writes logs', async () => {
		render(Page);
		await fireEvent.click(screen.getByRole('button', { name: '连接' })); // i18n-keep
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '断开' })).toBeInTheDocument(); // i18n-keep
		});
		expect(messages()).toContain('已连接到本地 runtime IPC'); // i18n-keep

		await fireEvent.click(screen.getByRole('button', { name: '断开' })); // i18n-keep
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '连接' })).toBeInTheDocument(); // i18n-keep
		});
		expect(messages()).toContain('已断开连接'); // i18n-keep
	});

	it('syncs endpoint inputs into settings and persists them to localStorage', async () => {
		render(Page);
		// Form labels are spans rather than label elements, so locate text inputs by class directly
		// (0 endpoint / 1 Orchestrator / 2-4 address, port, token of the remote registration card)
		const inputs = document.querySelectorAll<HTMLInputElement>('input.form-input');
		expect(inputs.length).toBe(5);
		await fireEvent.change(inputs[0], { target: { value: 'custom_pipe' } });
		expect(get(settings).ipcEndpoint).toBe('custom_pipe');
		expect(JSON.parse(localStorage.getItem('wingman-settings')!).ipcEndpoint).toBe('custom_pipe');

		// Orchestrator URL: blank value falls back to the default
		await fireEvent.change(inputs[1], { target: { value: '  ' } });
		expect(get(settings).orchestratorUrl).toBe('http://localhost:9527');
		await fireEvent.change(inputs[1], { target: { value: 'http://10.0.0.8:9527' } });
		expect(get(settings).orchestratorUrl).toBe('http://10.0.0.8:9527');
	});

	it('toggles app options and restores defaults', async () => {
		render(Page);
		// Scope to the Application card: the remote card's challenge checkbox shifts global indices
		const appCard = screen.getByText('应用程序').closest('.card')!; // i18n-keep
		const checkboxes = within(appCard).getAllByRole('checkbox');
		expect(checkboxes).toHaveLength(3); // minimize / auto reconnect / auto start
		await fireEvent.click(checkboxes[0]); // minimizeOnStart → true
		await fireEvent.click(checkboxes[1]); // autoReconnect → false
		await fireEvent.click(checkboxes[2]); // autoStart → true

		const level = screen.getByDisplayValue('info');
		await fireEvent.change(level, { target: { value: 'debug' } });

		expect(get(settings)).toMatchObject({ minimizeOnStart: true, autoReconnect: false, autoStart: true, logLevel: 'debug' });

		await fireEvent.click(screen.getByRole('button', { name: '恢复默认' })); // i18n-keep
		expect(get(settings)).toMatchObject({ minimizeOnStart: false, autoReconnect: true, autoStart: false, logLevel: 'info', ipcEndpoint: 'wingman' });
		expect(messages()).toContain('已恢复默认应用设置'); // i18n-keep
	});
});

describe('Settings page: profile management', () => {
	it('new profile: blank name skips creation, cancel closes, success creates and enters editing', async () => {
		render(Page);
		await fireEvent.click(screen.getByRole('button', { name: '新建配置' })); // i18n-keep
		expect(screen.getByPlaceholderText('配置名称')).toBeInTheDocument(); // i18n-keep

		// Blank-name creation is ignored
		await fireEvent.click(screen.getByRole('button', { name: '创建' })); // i18n-keep
		expect(get(profiles)).toHaveLength(0);

		// Cancel
		await fireEvent.click(screen.getByRole('button', { name: '取消' })); // i18n-keep
		expect(screen.queryByPlaceholderText('配置名称')).not.toBeInTheDocument(); // i18n-keep

		// Enter a name and create
		await fireEvent.click(screen.getByRole('button', { name: '新建配置' })); // i18n-keep
		await fireEvent.input(screen.getByPlaceholderText('配置名称'), { target: { value: 'MyProfile' } }); // i18n-keep
		await fireEvent.click(screen.getByRole('button', { name: '创建' })); // i18n-keep
		expect(get(profiles)).toHaveLength(1);
		expect(messages()).toContain('已创建配置: MyProfile'); // i18n-keep
		expect(screen.getByText('编辑: MyProfile')).toBeInTheDocument(); // i18n-keep
		expect(screen.queryByPlaceholderText('配置名称')).not.toBeInTheDocument(); // i18n-keep
	});

	it('renders the four resource sections and their empty hints in the editor', async () => {
		profiles.loadDevData();
		render(Page);
		// Select game1, which has colors
		await fireEvent.click(screen.getByText('游戏配置 1')); // i18n-keep

		expect(screen.getByText('颜色配置 (1)')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('HP')).toBeInTheDocument();
		expect(screen.getByText('容差 10')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('暂无图像配置')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('暂无触发器')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('暂无脚本')).toBeInTheDocument(); // i18n-keep
		// Window binding fields are filled back in
		expect(screen.getByDisplayValue('MyGame')).toBeInTheDocument();
		expect(screen.getByDisplayValue('mygame.exe')).toBeInTheDocument();
	});

	it('edits fields and saves (including hotkey uppercasing and whitespace trimming)', async () => {
		profiles.loadDevData();
		render(Page);
		await fireEvent.click(screen.getByText('游戏配置 1')); // i18n-keep

		const inputs = document.querySelectorAll<HTMLInputElement>('.editor-form input.form-input');
		// 0 name / 1 description / 2 window title / 3 process name
		await fireEvent.input(inputs[0], { target: { value: 'RenamedGame' } });
		await fireEvent.input(inputs[1], { target: { value: 'New description' } });
		await fireEvent.input(inputs[2], { target: { value: 'GameWindow' } });

		// Hotkey input: carries whitespace and lowercase letters
		const hotkeyInputs = [...document.querySelectorAll<HTMLInputElement>('.editor-form .form-group')]
			.filter(g => ['启动', '停止', '暂停/恢复', '急停'].includes(g.querySelector('.form-label')!.textContent!)) // i18n-keep
			.map(g => g.querySelector('input')!);
		await fireEvent.input(hotkeyInputs[0], { target: { value: ' f5 , ctrl+shift+p ' } });

		await fireEvent.click(screen.getByRole('button', { name: '保存', exact: true })); // i18n-keep
		await waitFor(() => {
			expect(messages()).toContain('已保存配置: RenamedGame'); // i18n-keep
		});
		const saved = get(profiles).find(p => p.name === 'RenamedGame')!;
		expect(saved.description).toBe('New description');
		expect(saved.window.title).toBe('GameWindow');
		expect(saved.hotkeys.start).toEqual(['F5', 'CTRL+SHIFT+P']);
	});

	it('shows the current badge after activating a profile', async () => {
		profiles.loadDevData();
		render(Page);

		const game1Card = screen.getByText('游戏配置 1').closest('.profile-card')!; // i18n-keep
		await fireEvent.click(game1Card.querySelector('[title="激活"]')!); // i18n-keep
		expect(get(activeProfile)?.id).toBe('game1');
		expect(game1Card.querySelector('.active-badge')?.textContent).toBe('当前'); // i18n-keep
		expect(game1Card.querySelector('[title="激活"]')).toBeNull(); // i18n-keep
	});

	it('exports to the clipboard and imports back from it', async () => {
		const clip = installClipboardStub();
		profiles.loadDevData();
		render(Page);

		// Export the default profile
		const defaultCard = screen.getByText('默认配置').closest('.profile-card')!; // i18n-keep
		await fireEvent.click(defaultCard.querySelector('[title="导出"]')!); // i18n-keep
		await waitFor(() => {
			expect(clip.written).toHaveLength(1);
		});
		const exported = JSON.parse(clip.written[0]);
		expect(exported.id).toBe('default');
		expect(messages()).toContain('配置已复制到剪贴板'); // i18n-keep

		// Import valid JSON (changed id and name) -> success
		clip.setNextRead(JSON.stringify({ ...exported, id: 'imported', name: 'ImportedProfile' }));
		await fireEvent.click(screen.getByRole('button', { name: '导入' })); // i18n-keep
		await waitFor(() => {
			expect(messages()).toContain('导入成功'); // i18n-keep
		});
		expect(get(profiles).some(p => p.id === 'imported' && p.name === 'ImportedProfile')).toBe(true);

		// Importing invalid JSON -> failure
		clip.setNextRead('{broken json');
		await fireEvent.click(screen.getByRole('button', { name: '导入' })); // i18n-keep
		await waitFor(() => {
			expect(messages()).toContain('导入失败'); // i18n-keep
		});
	});

	it('delete profile: confirm and cancel paths, with the editor panel resetting in sync', async () => {
		const confirmSpy = vi.spyOn(window, 'confirm');
		profiles.loadDevData();
		render(Page);

		// Select the default profile, then delete it -> the editor panel resets
		await fireEvent.click(screen.getByText('默认配置')); // i18n-keep
		expect(screen.getByText('编辑: 默认配置')).toBeInTheDocument(); // i18n-keep

		const defaultCard = screen.getByText('默认配置').closest('.profile-card')!; // i18n-keep
		const delBtn = defaultCard.querySelector('[title="删除"]')!; // i18n-keep

		// Cancel
		confirmSpy.mockReturnValue(false);
		await fireEvent.click(delBtn);
		expect(confirmSpy).toHaveBeenCalledWith(expect.stringContaining('默认配置')); // i18n-keep
		expect(get(profiles)).toHaveLength(2);
		expect(screen.getByText('编辑: 默认配置')).toBeInTheDocument(); // i18n-keep

		// Confirm
		confirmSpy.mockReturnValue(true);
		await fireEvent.click(delBtn);
		expect(get(profiles).map(p => p.id)).toEqual(['game1']);
		expect(messages()).toContain('已删除配置: 默认配置'); // i18n-keep
		expect(screen.getByText('从左侧选择一个配置进行编辑')).toBeInTheDocument(); // i18n-keep
	});
});
