import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import { logs } from '$lib/stores/logs';

/** Triggers page group 6 (invoke mode): add_trigger failure falls back to a local id, id fallback for unnamed script ops. */

beforeEach(() => {
	vi.resetModules();
	localStorage.removeItem('wingman-settings');
	localStorage.removeItem('wingman.theme');
});

afterEach(() => {
	vi.restoreAllMocks();
	delete (window as any).__TAURI_INVOKE__;
	document.body.innerHTML = '';
});

describe('triggers page: local fallback on create failure (invoke mode)', () => {
	it('add_trigger failure enters the empty edit state using the local fallbackId', async () => {
		(window as any).__TAURI_INVOKE__ = vi.fn((cmd: string) => {
			if (cmd === 'add_trigger') throw new Error('trigger quota');
			if (cmd === 'get_triggers') return [];
			return {};
		});
		const pageMod = await import('../src/routes/triggers/+page.svelte');
		const logsMod = await import('$lib/stores/logs');
		const testingLib = await import('@testing-library/svelte');
		testingLib.render(pageMod.default as any);
		await testingLib.fireEvent.click(testingLib.screen.getByRole('button', { name: '添加触发器' })); // i18n-keep: src-rendered button
		// add failure returns '' -> || fallbackId -> selectTrigger (not in the list) -> empty edit state
		await testingLib.waitFor(() => {
			expect(testingLib.screen.getByText('选择一个触发器')).toBeInTheDocument(); // i18n-keep: src-rendered title
		});
		await testingLib.waitFor(() => {
			expect(get(logsMod.logs).some(e => e.message === '已创建触发器')).toBe(true); // i18n-keep: src log message
		});
	});
});

describe('scripts page: unnamed script op logs', () => {
	it('pause log falls back to id for a script with both name and path empty', async () => {
		delete (window as any).__TAURI_INVOKE__;
		const pageMod = await import('../src/routes/scripts/+page.svelte');
		const logsMod = await import('$lib/stores/logs');
		const scriptsMod = await import('$lib/stores/scripts');
		const connMod = await import('$lib/stores/connection');
		const testingLib = await import('@testing-library/svelte');
		await connMod.connection.connect();
		scriptsMod.scripts.set([{ id: 'ghost', name: '', path: '', state: 'running', is_running: true, size: 0, error: '', loaded_at: 0 } as any]);
		testingLib.render(pageMod.default as any);
		await testingLib.waitFor(() => {
			expect(testingLib.screen.getByText('ID ghost')).toBeInTheDocument();
		});
		const item = testingLib.screen.getByText('ID ghost').closest('.script-item') as HTMLElement;
		const pauseBtn = [...item.querySelectorAll('button')].find(b => /暂停/.test(b.textContent || b.title || '')) as HTMLButtonElement; // i18n-keep: src-rendered label
		await testingLib.fireEvent.click(pauseBtn);
		await testingLib.waitFor(() => {
			expect(get(logsMod.logs).some(e => e.message === '已暂停脚本: ghost')).toBe(true); // i18n-keep: src log message
		});
	});
});

describe('actionValuePlaceholder (pure function exported by the module)', () => {
	it('known action types return their placeholder, unlisted types fall back to the generic one', async () => {
		const mod = await import('../src/routes/triggers/+page.svelte');
		expect(mod.actionValuePlaceholder('run_script')).toBe('scripts/farm.lua');
		expect(mod.actionValuePlaceholder('stop_script')).toBe('脚本名或路径'); // i18n-keep: src placeholder
		expect(mod.actionValuePlaceholder('log')).toBe('日志内容'); // i18n-keep: src placeholder
		// click/delay are rendered by dedicated fields, so they hit the fallback
		expect(mod.actionValuePlaceholder('click')).toBe('参数'); // i18n-keep: src fallback
		expect(mod.actionValuePlaceholder('delay')).toBe('参数'); // i18n-keep: src fallback
	});
});
