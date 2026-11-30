import { describe, it, expect, vi, beforeEach } from 'vitest';
import { render, screen } from '@testing-library/svelte';
import Page from '../src/routes/updates/+page.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
	await connection.disconnect();
});

describe('updates page (dev mode)', () => {
	it('disconnected shows the unavailable notice', () => {
		render(Page);
		expect(screen.getByText('更新功能当前不可用')).toBeInTheDocument(); // i18n-keep: src-rendered notice
		// status badge and "status" metric card share the same text; both occurrences asserted
		expect(screen.getAllByText('runtime IPC 未连接').length).toBe(2); // i18n-keep: src-rendered label
		expect(screen.queryByRole('button', { name: '检查更新' })).not.toBeInTheDocument(); // i18n-keep: src-rendered button
	});

	it('connected but updates disabled shows the configuration notice', async () => {
		await connection.connect();
		render(Page);
		// status badge, "status" metric card and notice card title share the same text
		expect(screen.getAllByText('更新检测未启用').length).toBe(3); // i18n-keep: src-rendered label
		expect(screen.getByText('runtime 的 [update] 段未配置或已关闭。请确认 enabled 与 base_url 均已设置。')).toBeInTheDocument(); // i18n-keep: src-rendered notice
	});
});
