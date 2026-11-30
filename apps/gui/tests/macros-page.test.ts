import { describe, it, expect, vi, beforeEach } from 'vitest';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import { get } from 'svelte/store';
import Page from '../src/routes/macros/+page.svelte';
import { connection } from '$lib/stores/connection';
import { macros } from '$lib/stores/macros';
import { logs } from '$lib/stores/logs';

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
	await connection.disconnect();
});

describe('macro recording page (dev mode)', () => {
	it('shows an unavailable notice when disconnected', () => {
		render(Page);
		expect(screen.getByText('宏功能当前不可用')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('runtime IPC 未连接')).toBeInTheDocument(); // i18n-keep
		expect(screen.queryByRole('button', { name: '开始录制' })).not.toBeInTheDocument(); // i18n-keep
	});

	it('renders metric cards and idle state after connecting', async () => {
		await connection.connect();
		render(Page);
		expect(screen.getByText('准备就绪')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('录制控制')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('回放参数')).toBeInTheDocument(); // i18n-keep
		expect(screen.getByText('保存与载入')).toBeInTheDocument(); // i18n-keep
		// metrics: 0 captured, 100% speed, 1 repeat, idle status
		expect(screen.getByText('0')).toBeInTheDocument();
		expect(screen.getByText('100%')).toBeInTheDocument();
		expect(screen.getByText('空闲')).toBeInTheDocument(); // i18n-keep
	});

	it('recording is a no-op in dev mode, with prompts for empty save/load paths', async () => {
		await connection.connect();
		render(Page);

		await fireEvent.click(screen.getByRole('button', { name: '开始录制' })); // i18n-keep
		expect(screen.getByText('当前未录制')).toBeInTheDocument(); // no-op leaves the state unchanged // i18n-keep

		await fireEvent.click(screen.getByRole('button', { name: '保存为 JSON' })); // i18n-keep
		await fireEvent.click(screen.getByRole('button', { name: '载入宏文件' })); // i18n-keep
		const messages = get(logs).map(e => e.message);
		expect(messages).toContain('请输入保存路径'); // i18n-keep
		expect(messages).toContain('请输入载入路径'); // i18n-keep
		expect(messages.every((m, i) => get(logs)[i].type === 'warning')).toBe(true);
	});

	it('disables the clear-session button when no events exist in dev mode', async () => {
		await connection.connect();
		render(Page);
		expect(screen.getByRole('button', { name: '清空会话' })).toBeDisabled(); // i18n-keep
	});
});
