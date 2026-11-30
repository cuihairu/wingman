import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/settings/+page.svelte';
import { connection } from '$lib/stores/connection';
import { settings } from '$lib/stores/settings';
import { logs } from '$lib/stores/logs';
import { profiles, type GameProfile } from '$lib/stores/profiles';

/**
 * Settings page group 4: every remote-link state switch branch, non-empty editor collections,
 * and the log-level switch write path.
 * See settings-page.test.ts for the empty editor state, settings-invoke for invoke state branches.
 */

function fullProfile(id: string, extra: Partial<GameProfile> = {}): GameProfile {
	return {
		id,
		name: `Profile ${id}`,
		version: '1.0',
		description: 'Demo description',
		window: { title: '', className: '', processName: '', exactMatch: false, fullscreen: false },
		colors: [
			{ name: 'HealthBarRed', r: 255, g: 0, b: 0, tolerance: 12 },
			{ name: 'ManaBlue', r: 0, g: 120, b: 255, tolerance: 8 },
		],
		images: [{ name: 'MainMenuLogo', path: 'images/logo.png' }],
		triggers: [
			{ name: 'Heal', type: 'color_found', enabled: true },
			{ name: 'Alert', type: 'pixel_changed', enabled: false },
		],
		scripts: [{ name: 'farm', path: 'scripts/farm.lua' }],
		hotkeys: { start: ['F5'], stop: ['F6'], pause: ['F7'], emergencyStop: ['F12'] },
		settings: {},
		...extra,
	} as GameProfile;
}

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
	settings.update({ logLevel: 'info' });
	for (const p of get(profiles)) await profiles.remove(p.id);
	await connection.disconnect();
});

afterEach(() => {
	vi.restoreAllMocks();
});

describe('Settings page: remote-link status view', () => {
	it.each([
		['connected', '已连接'], // i18n-keep
		['connecting', '连接中'], // i18n-keep
		['reconnecting', '重连中'], // i18n-keep
		['error', '连接错误'], // i18n-keep
		['disconnected', '未连接'], // i18n-keep
	])('remote state %s renders %s', async (state, text) => {
		connection.setRemoteState(state as any, '');
		render(Page);
		expect(screen.getByText(new RegExp(`远程链路: ${text}`))).toBeInTheDocument(); // i18n-keep
	});
});

describe('Settings page: non-empty editor collections', () => {
	it('renders colors, images, triggers, and scripts item by item', async () => {
		await profiles.importFromJson(JSON.stringify(fullProfile('rich')));
		render(Page);
		await fireEvent.click(screen.getByText('Profile rich'));
		await waitFor(() => {
			expect(screen.getByText('编辑: Profile rich')).toBeInTheDocument(); // i18n-keep
		});

		// Colors: name + tolerance
		expect(screen.getByText('HealthBarRed')).toBeInTheDocument();
		expect(screen.getByText('ManaBlue')).toBeInTheDocument();
		expect(screen.getByText('容差 12')).toBeInTheDocument(); // i18n-keep

		// Images: name + path
		expect(screen.getByText('MainMenuLogo')).toBeInTheDocument();
		expect(screen.getByText('images/logo.png')).toBeInTheDocument();

		// Triggers: both enabled and disabled sides (item-detail shows the type field)
		expect(screen.getByText(/color_found · 启用/)).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText(/pixel_changed · 禁用/)).toBeInTheDocument(); // i18n-keep

		// Scripts (non-empty collection renders, no empty-state hint)
		expect(screen.queryByText('暂无脚本')).not.toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('farm')).toBeInTheDocument();
	});
});

describe('Settings page: log-level switch', () => {
	it('updates settings.logLevel when the select changes', async () => {
		render(Page);
		const select = screen.getByDisplayValue('info') as HTMLSelectElement;
		await fireEvent.change(select, { target: { value: 'warn' } });
		await waitFor(() => {
			expect(get(settings).logLevel).toBe('warn');
		});
	});
});
