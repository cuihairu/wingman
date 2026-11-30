import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/settings/+page.svelte';
import { connection } from '$lib/stores/connection';
import { settings } from '$lib/stores/settings';
import { logs } from '$lib/stores/logs';
import { profiles, type GameProfile } from '$lib/stores/profiles';
import { installClipboardStub } from './helpers/test-utils';

/**
 * Settings page group 3: full hotkey field editing, the new-profile dialog (Enter submits), and the empty-clipboard import guard.
 * See settings-page-2 for the editor panel and app settings, settings-invoke for invoke state branches.
 */

function fullProfile(id: string): GameProfile {
	return {
		id,
		name: `Profile ${id}`,
		version: '1.0',
		description: '',
		window: { title: '', className: '', processName: '', exactMatch: false, fullscreen: false },
		colors: [], images: [], triggers: [],
		scripts: [],
		hotkeys: { start: ['F5'], stop: ['F6'], pause: ['F7'], emergencyStop: ['F12'] },
		settings: {},
	};
}

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
	for (const p of get(profiles)) await profiles.remove(p.id);
	await connection.connect();
});

afterEach(() => {
	vi.restoreAllMocks();
});

describe('Settings page: hotkey editing', () => {
	it('saves all four hotkey fields (start/stop/pause/emergency stop) after editing', async () => {
		await profiles.importFromJson(JSON.stringify(fullProfile('p1')));
		render(Page);
		await fireEvent.click(screen.getByText('Profile p1'));
		await waitFor(() => {
			expect(screen.getByText('编辑: Profile p1')).toBeInTheDocument(); // i18n-keep
		});

		// Four hotkey inputs, located via their F5/F6/F7/F12 placeholders
		await fireEvent.input(screen.getByPlaceholderText('F5'), { target: { value: 'f8' } });
		await fireEvent.input(screen.getByPlaceholderText('F6'), { target: { value: 'f9' } });
		await fireEvent.input(screen.getByPlaceholderText('F7'), { target: { value: 'f10' } });
		await fireEvent.input(screen.getByPlaceholderText('F12'), { target: { value: 'f11' } });

		await fireEvent.click(screen.getByRole('button', { name: '保存' })); // i18n-keep
		await waitFor(() => {
			const saved = get(profiles)[0];
			expect(saved.hotkeys.start).toEqual(['F8']);
			expect(saved.hotkeys.stop).toEqual(['F9']);
			expect(saved.hotkeys.pause).toEqual(['F10']);
			expect(saved.hotkeys.emergencyStop).toEqual(['F11']);
		});
	});
});

describe('Settings page: create and import edge cases', () => {
	it('creates the profile when Enter is pressed in the new dialog', async () => {
		render(Page);
		await fireEvent.click(screen.getByRole('button', { name: '新建配置' })); // i18n-keep
		const input = screen.getByPlaceholderText('配置名称'); // i18n-keep
		await fireEvent.input(input, { target: { value: 'CreatedOnEnter' } });
		await fireEvent.keyDown(input, { key: 'Enter' });

		await waitFor(() => {
			expect(screen.getByText('CreatedOnEnter')).toBeInTheDocument();
		});
		expect(get(logs).some(e => e.message === '已创建配置: CreatedOnEnter')).toBe(true); // i18n-keep
	});

	it('returns early with no logs when the clipboard content is empty', async () => {
		const clip = installClipboardStub();
		clip.setNextRead('');
		render(Page);

		await fireEvent.click(screen.getByRole('button', { name: '导入' })); // i18n-keep
		await new Promise(r => setTimeout(r, 100));
		expect(get(logs).some(e => e.message.includes('导入成功') || e.message.includes('导入失败'))).toBe(false); // i18n-keep
	});
});
