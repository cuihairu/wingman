import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/settings/+page.svelte';
import { connection } from '$lib/stores/connection';
import { settings } from '$lib/stores/settings';
import { logs } from '$lib/stores/logs';
import { profiles, type GameProfile } from '$lib/stores/profiles';

/** Settings page, group 2: non-empty edit-panel sections, checkboxes and connection failure path (basics in settings-page.test.ts) */

function fullProfile(id: string): GameProfile {
	return {
		id,
		name: `Profile ${id}`,
		version: '1.0',
		description: 'Full profile',
		window: { title: 'Game Window', className: '', processName: 'game.exe', exactMatch: false, fullscreen: true },
		colors: [{ name: 'Health Red', r: 255, g: 0, b: 0, tolerance: 12 }],
		images: [{ name: 'Button Image', path: 'assets/button.png' }],
		triggers: [{ name: 'HP Drop Trigger', type: 'color_found', enabled: true }],
		scripts: [{ name: 'Main Script', path: 'scripts/main.lua', autoStart: true, restartOnCrash: false, priority: 0 }],
		hotkeys: { start: ['F5'], stop: ['F6'], pause: ['F7'], emergencyStop: ['F12'] },
		settings: {},
	};
}

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
	// profiles is a module-level singleton; clear profiles injected by previous cases
	for (const p of get(profiles)) await profiles.remove(p.id);
	await connection.connect();
});

afterEach(() => {
	vi.restoreAllMocks();
});

describe('Settings page: profile edit panel', () => {
	it('non-empty resource sections render color/image/trigger/script details', async () => {
		await profiles.importFromJson(JSON.stringify(fullProfile('p1')));
		render(Page);

		await fireEvent.click(screen.getByText('Profile p1'));
		await waitFor(() => {
			expect(screen.getByText('编辑: Profile p1')).toBeInTheDocument(); // i18n-keep: "编辑: " prefix rendered by src/routes/settings/+page.svelte
		});

		// colors: name + tolerance
		expect(screen.getByText('Health Red')).toBeInTheDocument();
		expect(screen.getByText('容差 12')).toBeInTheDocument(); // i18n-keep: rendered text from src/routes/settings/+page.svelte
		// images: name + path
		expect(screen.getByText('Button Image')).toBeInTheDocument();
		expect(screen.getByText('assets/button.png')).toBeInTheDocument();
		// triggers: type and enabled state
		expect(screen.getByText('HP Drop Trigger')).toBeInTheDocument();
		expect(screen.getByText('color_found · 启用')).toBeInTheDocument(); // i18n-keep: rendered text from src/routes/settings/+page.svelte
		// scripts: path
		expect(screen.getByText('Main Script')).toBeInTheDocument();
		expect(screen.getByText('scripts/main.lua')).toBeInTheDocument();

		// empty-state hints no longer appear
		expect(screen.queryByText('暂无颜色配置')).not.toBeInTheDocument(); // i18n-keep: rendered empty-state text from src/routes/settings/+page.svelte
		expect(screen.queryByText('暂无图像配置')).not.toBeInTheDocument(); // i18n-keep
		expect(screen.queryByText('暂无触发器')).not.toBeInTheDocument(); // i18n-keep
		expect(screen.queryByText('暂无脚本')).not.toBeInTheDocument(); // i18n-keep
	});

	it('window binding field edits: title/process name/exact match/fullscreen toggle', async () => {
		await profiles.importFromJson(JSON.stringify(fullProfile('p1')));
		render(Page);
		await fireEvent.click(screen.getByText('Profile p1'));
		await waitFor(() => {
			expect(screen.getByText('编辑: Profile p1')).toBeInTheDocument(); // i18n-keep: "编辑: " prefix rendered by src/routes/settings/+page.svelte
		});

		await fireEvent.input(screen.getByPlaceholderText('窗口标题（模糊匹配）'), { target: { value: 'New Title' } }); // i18n-keep: rendered placeholder from src/routes/settings/+page.svelte
		await fireEvent.input(screen.getByPlaceholderText('game.exe'), { target: { value: 'new.exe' } });

		const exact = screen.getByText('精确匹配').closest('label')!.querySelector('input') as HTMLInputElement; // i18n-keep: rendered label from src/routes/settings/+page.svelte
		expect(exact.checked).toBe(false);
		await fireEvent.click(exact);
		expect(exact.checked).toBe(true);

		const fullscreen = screen.getByText('全屏模式').closest('label')!.querySelector('input') as HTMLInputElement; // i18n-keep: rendered label from src/routes/settings/+page.svelte
		expect(fullscreen.checked).toBe(true); // fullProfile defaults to fullscreen
		await fireEvent.click(fullscreen);
		expect(fullscreen.checked).toBe(false);

		// save persists all edits
		await fireEvent.click(screen.getByRole('button', { name: '保存' })); // i18n-keep: rendered button label from src/routes/settings/+page.svelte
		await waitFor(() => {
			expect(get(logs).some(e => e.message === '已保存配置: Profile p1')).toBe(true); // i18n-keep: "已保存配置: " prefix in log produced by src/routes/settings/+page.svelte
		});
		const saved = get(profiles)[0];
		expect(saved.window.title).toBe('New Title');
		expect(saved.window.processName).toBe('new.exe');
		expect(saved.window.exactMatch).toBe(true);
		expect(saved.window.fullscreen).toBe(false);
	});

	it('description and hotkey edits then save', async () => {
		await profiles.importFromJson(JSON.stringify(fullProfile('p1')));
		render(Page);
		await fireEvent.click(screen.getByText('Profile p1'));
		await waitFor(() => {
			expect(screen.getByText('编辑: Profile p1')).toBeInTheDocument(); // i18n-keep: "编辑: " prefix rendered by src/routes/settings/+page.svelte
		});

		const descInput = screen.getByDisplayValue('Full profile');
		await fireEvent.input(descInput, { target: { value: 'New Description' } });

		// emergency hotkey: lowercase + extra spaces → uppercase, whitespace stripped
		const emergencyInput = screen.getByDisplayValue('F12');
		await fireEvent.input(emergencyInput, { target: { value: 'ctrl+shift+x, f9' } });

		await fireEvent.click(screen.getByRole('button', { name: '保存' })); // i18n-keep
		await waitFor(() => {
			const saved = get(profiles)[0];
			expect(saved.description).toBe('New Description');
			expect(saved.hotkeys.emergencyStop).toEqual(['CTRL+SHIFT+X', 'F9']);
		});
	});

	it('set-as-current button activates the profile', async () => {
		await profiles.importFromJson(JSON.stringify(fullProfile('p1')));
		await profiles.importFromJson(JSON.stringify(fullProfile('p2')));
		render(Page);
		await fireEvent.click(screen.getByText('Profile p1'));
		await waitFor(() => {
			expect(screen.getByText('编辑: Profile p1')).toBeInTheDocument(); // i18n-keep
		});
		await fireEvent.click(screen.getByRole('button', { name: '设为当前' })); // i18n-keep: rendered button label from src/routes/settings/+page.svelte
		await waitFor(() => {
			expect(get(profiles).find(p => p.id === 'p1')?.id).toBeTruthy();
		});
		// the active badge appears in the list
		await waitFor(() => {
			expect(screen.getByText('当前')).toBeInTheDocument(); // i18n-keep: rendered active badge from src/routes/settings/+page.svelte
		});
	});
});

describe('Settings page: application setting edges', () => {
	it('clearing the orchestrator address falls back to the default', async () => {
		render(Page);
		const input = screen.getByPlaceholderText('http://localhost:9527') as HTMLInputElement;
		await fireEvent.input(input, { target: { value: 'http://elsewhere:1' } });
		await fireEvent.change(input, { target: { value: '   ' } });
		await waitFor(() => {
			expect(get(settings).orchestratorUrl).toBe('http://localhost:9527');
		});
	});

	it('log level changes persist', async () => {
		render(Page);
		const select = screen.getByDisplayValue('info') as HTMLSelectElement;
		await fireEvent.change(select, { target: { value: 'warn' } });
		await waitFor(() => {
			expect(get(settings).logLevel).toBe('warn');
		});
	});

	it('connection failure writes an error log', async () => {
		await connection.disconnect();
		vi.spyOn(connection, 'connect').mockRejectedValue(new Error('endpoint missing'));
		render(Page);

		// while disconnected the button is "connect"; clicking takes the connect-failure branch
		await fireEvent.click(screen.getByRole('button', { name: '连接', exact: true })); // i18n-keep: rendered button label from src/routes/settings/+page.svelte
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'error' && e.message === '连接失败: Error: endpoint missing')).toBe(true); // i18n-keep: log message produced by src/routes/settings/+page.svelte
		});
	});
});
