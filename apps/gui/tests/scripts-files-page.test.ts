import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, within, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/scripts/+page.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';

/**
 * Tests for the scripts page "script file management" panel (covers file
 * management only; other page behavior is in scripts-page.test.ts).
 * Dev mode verifies interaction smoke; invoke mode verifies the wiring
 * parameters of the Rust commands. File management does not depend on the
 * runtime IPC: create/delete/browse work while disconnected; "start"
 * still requires a connection.
 */

function fileRow(path: string): HTMLElement {
	const name = path.split('/').pop() || path;
	return screen.getByText(name, { selector: '.file-name' }).closest('.file-row') as HTMLElement;
}

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	logs.clear();
	await connection.connect();
});

afterEach(() => {
	delete (window as any).__TAURI_INVOKE__;
});

describe('File management panel (dev mode)', () => {
	it('renders the demo file tree and root; dir rows disabled, file rows clickable', async () => {
		render(Page);

		await waitFor(() => {
			expect(screen.getByText('triggers.lua', { selector: '.file-name' })).toBeInTheDocument();
		});
		expect(screen.getByText('example.py', { selector: '.file-name' })).toBeInTheDocument();
		expect(screen.getByText('/dev/demo/scripts-root')).toBeInTheDocument();

		const dirRow = fileRow('config');
		expect(dirRow).toBeDisabled();
		expect(fileRow('scripts/example.lua')).toBeEnabled();
	});

	it('clicking a file selects it and shows a read-only preview', async () => {
		render(Page);

		await fireEvent.click(fileRow('scripts/example.lua'));

		await waitFor(() => {
			expect(screen.getByText('scripts/example.lua', { selector: '.preview-path' })).toBeInTheDocument();
			expect(screen.getByText(/dev 预览: scripts\/example.lua/)).toBeInTheDocument(); // i18n-keep: dev preview text produced by src/stores/script-files.ts
		});
		expect(fileRow('scripts/example.lua')).toHaveClass('selected');
	});

	it('creating a file: relative path input lands in the list and auto-previews', async () => {
		render(Page);

		const input = screen.getByPlaceholderText('新建文件相对路径，如 scripts/new.lua'); // i18n-keep: rendered placeholder from src/routes/scripts/+page.svelte
		await fireEvent.input(input, { target: { value: 'scripts/fresh.lua' } });
		await fireEvent.click(screen.getByRole('button', { name: '新建' })); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte

		await waitFor(() => {
			expect(screen.getByText('fresh.lua', { selector: '.file-name' })).toBeInTheDocument();
		});
		const logEntries = get(logs);
		expect(logEntries.some(e => e.message.includes('已新建脚本文件: scripts/fresh.lua'))).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
	});

	it('delete uses two-step confirm: first arms, second removes', async () => {
		render(Page);
		await waitFor(() => {
			expect(screen.getByText('example.lua', { selector: '.file-name' })).toBeInTheDocument();
		});

		// delete button in the preview panel (two-step confirm for the same file)
		await fireEvent.click(fileRow('scripts/example.lua'));
		const previewDelete = await waitFor(() =>
			screen.getByRole('button', { name: '删除' }) // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		);
		await fireEvent.click(previewDelete);
		expect(screen.getByRole('button', { name: '确认删除' })).toBeInTheDocument(); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte

		await fireEvent.click(screen.getByRole('button', { name: '确认删除' })); // i18n-keep
		await waitFor(() => {
			expect(screen.queryByText('example.lua', { selector: '.file-name' })).not.toBeInTheDocument();
		});
		const logEntries = get(logs);
		expect(logEntries.some(e => e.message.includes('已删除脚本文件: scripts/example.lua'))).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
	});

	it('inline delete button and preview delete button share the two-step state', async () => {
		render(Page);
		await waitFor(() => {
			expect(screen.getByText('triggers.lua', { selector: '.file-name' })).toBeInTheDocument();
		});

		const row = fileRow('config/triggers.lua');
		const inlineDelete = within(row).getByText('删'); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		await fireEvent.click(inlineDelete);
		await waitFor(() => {
			expect(within(fileRow('config/triggers.lua')).getByText('确认')).toBeInTheDocument(); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		});
	});
});

describe('File management panel (invoke mode)', () => {
	it('bridges the Rust commands: list/preview/create/delete/start args and logs', async () => {
		const calls: Array<{ cmd: string; args?: Record<string, unknown> }> = [];
		(window as any).__TAURI_INVOKE__ = vi.fn(async (cmd: string, args?: Record<string, unknown>) => {
			calls.push({ cmd, args });
			switch (cmd) {
				case 'connect_ipc':
					return {};
				case 'get_ipc_state':
					return { connected: true, endpoint: 'wingman' };
				case 'get_system_status':
					return { server: 'w', version: '1', uptime: 1, running_scripts: 0, paused: false };
				case 'get_scripts_root':
					return { root: '/opt/wm/scripts', source: 'setting' };
				case 'list_script_files':
					return {
						entries: [
							{ path: 'scripts', name: 'scripts', is_dir: true, size: 0, modified: 100 },
							{ path: 'scripts/plan.lua', name: 'plan.lua', is_dir: false, size: 64, modified: 200 },
						],
						truncated: false,
					};
				case 'read_script_file':
					return { path: 'scripts/plan.lua', content: '-- plan body', size: 13, modified: 200 };
				case 'write_script_file':
					return { path: args?.path, name: 'made.lua', is_dir: false, size: 0, modified: 300 };
				case 'delete_script_file':
					return null;
				case 'start_script':
					return { script_id: 's1', status: 'running' };
				case 'get_scripts':
					return [];
				default:
					return null;
			}
		});

		vi.resetModules();
		const [connectionMod, pageMod, testingLib] = await Promise.all([
			import('$lib/stores/connection'),
			import('../src/routes/scripts/+page.svelte'),
			import('@testing-library/svelte'),
		]);
		const rtl = testingLib as typeof import('@testing-library/svelte');
		await connectionMod.connection.connect();

		rtl.render(pageMod.default);
		const screen2 = rtl.screen;
		const { waitFor: wait } = rtl;

		// the list comes from list_script_files
		await wait(() => {
			expect(screen2.getByText('plan.lua', { selector: '.file-name' })).toBeInTheDocument();
		});

		// select → read_script_file preview
		await rtl.fireEvent.click(screen2.getByText('plan.lua', { selector: '.file-name' }));
		await wait(() => {
			expect(screen2.getByText('-- plan body')).toBeInTheDocument();
		});
		expect(calls.some(c => c.cmd === 'read_script_file' && c.args?.path === 'scripts/plan.lua')).toBe(true);

		// start the selected file → start_script uses the selected path
		await rtl.fireEvent.click(screen2.getByRole('button', { name: '启动', exact: true })); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		await wait(() => {
			expect(calls.some(c => c.cmd === 'start_script' && c.args?.path === 'scripts/plan.lua')).toBe(true);
		});

		// create → write_script_file with empty content
		const input = screen2.getByPlaceholderText('新建文件相对路径，如 scripts/new.lua'); // i18n-keep: rendered placeholder from src/routes/scripts/+page.svelte
		await rtl.fireEvent.input(input, { target: { value: 'scripts/made.lua' } });
		await rtl.fireEvent.click(screen2.getByRole('button', { name: '新建' })); // i18n-keep
		await wait(() => {
			expect(calls.some(c => c.cmd === 'write_script_file' && c.args?.path === 'scripts/made.lua' && c.args?.content === '')).toBe(true);
		});

		// two-step delete → delete_script_file
		await rtl.fireEvent.click(screen2.getByRole('button', { name: '删除' })); // i18n-keep
		await rtl.fireEvent.click(screen2.getByRole('button', { name: '确认删除' })); // i18n-keep
		await wait(() => {
			expect(calls.some(c => c.cmd === 'delete_script_file' && c.args?.path === 'scripts/made.lua')).toBe(true);
		});
		expect(screen2.queryByText('made.lua', { selector: '.file-name' })).not.toBeInTheDocument();
	});
});
