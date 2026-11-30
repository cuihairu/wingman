import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/settings/+page.svelte';
import { connection } from '$lib/stores/connection';
import { settings } from '$lib/stores/settings';
import { logs } from '$lib/stores/logs';
import { profiles } from '$lib/stores/profiles';
import { installClipboardStub } from './helpers/test-utils';

/**
 * Settings page group 5: deleting a profile that is not being edited (the else side of the editingProfile reset guard),
 * and a failed export (exportToJson returns null) writing neither clipboard nor logs.
 */

function messages(): string[] {
	return get(logs).map(e => e.message);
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

describe('Settings page: deleting a profile that is not being edited', () => {
	it('keeps the editor empty state when deleting with no editor panel open', async () => {
		vi.spyOn(window, 'confirm').mockReturnValue(true);
		profiles.loadDevData();
		render(Page);
		// No profile selected: the editor shows its empty state
		expect(screen.getByText('从左侧选择一个配置进行编辑')).toBeInTheDocument(); // i18n-keep

		const game1Card = screen.getByText('游戏配置 1').closest('.profile-card') as HTMLElement; // i18n-keep
		await fireEvent.click(game1Card.querySelector('[title="删除"]')!); // i18n-keep
		await waitFor(() => {
			expect(messages()).toContain('已删除配置: 游戏配置 1'); // i18n-keep
		});
		// editingProfile was null: the reset guard takes the else branch, panel stays empty
		expect(screen.getByText('从左侧选择一个配置进行编辑')).toBeInTheDocument(); // i18n-keep
		expect(get(profiles).map(p => p.id)).toEqual(['default']);
	});
});

describe('Settings page: export failure', () => {
	it('writes nothing to the clipboard or logs when exportToJson returns null', async () => {
		const clip = installClipboardStub();
		profiles.loadDevData();
		vi.spyOn(profiles, 'exportToJson').mockResolvedValue(null);
		render(Page);

		const defaultCard = screen.getByText('默认配置').closest('.profile-card') as HTMLElement; // i18n-keep
		await fireEvent.click(defaultCard.querySelector('[title="导出"]')!); // i18n-keep
		await new Promise(r => setTimeout(r, 50));
		expect(clip.written).toHaveLength(0);
		expect(messages()).not.toContain('配置已复制到剪贴板'); // i18n-keep
	});
});
