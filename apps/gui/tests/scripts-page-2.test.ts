import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, within, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/scripts/+page.svelte';
import { router } from '$lib/router.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';
import { scripts, type ScriptInfo } from '$lib/stores/scripts';
import { scriptFiles } from '$lib/stores/script-files';

/**
 * Scripts page, group 2: failure/disconnected/boundary branches, quick-start
 * list and root directory switching. Smoke and filtering are in
 * scripts-page.test.ts; file management in scripts-files-page.test.ts.
 * jsdom's fireEvent does not block disabled buttons, so they can be clicked
 * directly to exercise the disconnected guard branches.
 */

function makeScript(id: string, state: ScriptInfo['state'], extra: Partial<ScriptInfo> = {}): ScriptInfo {
	return {
		id,
		name: `${id}.lua`,
		path: `scripts/${id}.lua`,
		size: 1024,
		is_running: state === 'running',
		state,
		error: '',
		loaded_at: 0,
		...extra,
	};
}

function itemOf(name: string): HTMLElement {
	return screen.getByText(name).closest('.script-item') as HTMLElement;
}

function logMessages(): string[] {
	return get(logs).map(e => e.message);
}

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	scripts.set([]);
	logs.clear();
	// scriptFiles is a module-level singleton; reset root/entries to avoid leakage between "change directory" cases
	await scriptFiles.setRoot('');
	scriptFiles.set([]);
	await connection.connect();
});

afterEach(() => {
	vi.restoreAllMocks();
});

describe('Scripts page: uptime and quick-start list', () => {
	it('uptime formats by tier: minutes/hours/days/invalid', async () => {
		const now = Date.now();
		scripts.set([
			makeScript('fresh', 'running', { loaded_at: now - 65_000 }),
			makeScript('hourly', 'running', { loaded_at: now - 7_200_000 }),
			makeScript('daily', 'running', { loaded_at: now - 90_000_000 }),
			makeScript('future', 'running', { loaded_at: now + 60_000 }),
		]);
		render(Page);

		const uptimeOf = (id: string) => within(itemOf(`${id}.lua`)).getByText(/^⏱ /).textContent;
		expect(uptimeOf('fresh')).toMatch(/^⏱ 1m \d+s$/);
		expect(uptimeOf('hourly')).toBe('⏱ 2h 0m');
		expect(uptimeOf('daily')).toBe('⏱ 1d 1h');
		// loaded_at later than the current tick → formatDuration negative → '-'
		expect(uptimeOf('future')).toBe('⏱ -');
	});

	it('quick-start list renders lua/python tags and MB size; clicking starts', async () => {
		render(Page);
		await waitFor(() => {
			expect(screen.getByText('triggers.lua', { selector: '.file-name' })).toBeInTheDocument();
		});
		// inject a large file to verify the MB tier
		scriptFiles.set([
			{ path: 'scripts/big.py', name: 'big.py', is_dir: false, size: 1.5 * 1024 * 1024, modified: Date.now() },
			{ path: 'scripts/mini.lua', name: 'mini.lua', is_dir: false, size: 512, modified: Date.now() },
			{ path: 'notes.txt', name: 'notes.txt', is_dir: false, size: 10, modified: Date.now() },
		]);

		await waitFor(() => {
			expect(screen.getByText('big.py', { selector: '.quick-card strong' })).toBeInTheDocument();
		});
		const pyCard = screen.getByText('big.py', { selector: '.quick-card strong' }).closest('.quick-card')!;
		expect(within(pyCard).getByText('python')).toBeInTheDocument();
		expect(within(pyCard).getByText('1.5 MB')).toBeInTheDocument();

		const luaCard = screen.getByText('mini.lua', { selector: '.quick-card strong' }).closest('.quick-card')!;
		expect(within(luaCard).getByText('lua')).toBeInTheDocument();
		// files that are not .lua/.py/.json/.toml do not enter the quick list
		expect(screen.queryByText('notes.txt', { selector: '.quick-card strong' })).not.toBeInTheDocument();

		await fireEvent.click(luaCard);
		await waitFor(() => {
			// dev-mode start only toggles the state of an existing entry; new paths rely on the success log
			expect(logMessages().some(m => m === '已启动脚本: scripts/mini.lua')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});
	});

	it('quick list shows an empty-state hint when empty', async () => {
		render(Page);
		await waitFor(() => {
			expect(screen.getByText('triggers.lua', { selector: '.file-name' })).toBeInTheDocument();
		});
		scriptFiles.set([{ path: 'readme.md', name: 'readme.md', is_dir: false, size: 3, modified: Date.now() }]);
		await waitFor(() => {
			expect(screen.getByText('脚本目录暂无可启动文件，可在下方文件管理中新建')).toBeInTheDocument(); // i18n-keep: rendered empty-state text from src/routes/scripts/+page.svelte
		});
	});
});

describe('Scripts page: operation guards and failure paths', () => {
	it('when disconnected, single and bulk ops write error logs', async () => {
		await connection.disconnect();
		scripts.set([makeScript('r1', 'running')]);
		render(Page);

		await fireEvent.click(within(itemOf('r1.lua')).getByRole('button', { name: '暂停' })); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		await waitFor(() => {
			expect(logMessages().some(m => m === '未连接到 runtime IPC')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});

		// bulk ops are blocked by the guard too (jsdom can click disabled buttons)
		await fireEvent.click(screen.getByRole('button', { name: /全部暂停/ })); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		await fireEvent.click(screen.getByRole('button', { name: /全部恢复/ })); // i18n-keep
		await fireEvent.click(screen.getByRole('button', { name: /全部停止/ })); // i18n-keep
		const guardLogs = logMessages().filter(m => m === '未连接到 runtime IPC'); // i18n-keep
		expect(guardLogs.length).toBeGreaterThanOrEqual(4);
	});

	it('single-op failure writes an error log and resets busy state', async () => {
		scripts.set([makeScript('r1', 'running')]);
		vi.spyOn(scripts, 'pause').mockRejectedValue(new Error('ipc down'));
		render(Page);

		const btn = within(itemOf('r1.lua')).getByRole('button', { name: '暂停' }); // i18n-keep
		await fireEvent.click(btn);
		await waitFor(() => {
			expect(logMessages().some(m => m === '暂停失败: Error: ipc down' && get(logs).find(e => e.message === '暂停失败: Error: ipc down')?.type === 'error')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});
		// busy reset: the button label recovers from …
		await waitFor(() => {
			expect(within(itemOf('r1.lua')).getByRole('button', { name: '暂停' })).toBeInTheDocument(); // i18n-keep
		});
	});

	it('restart success writes a restart log (the retry entry for error scripts)', async () => {
		scripts.set([makeScript('bad', 'error', { error: 'boom' })]);
		render(Page);

		await fireEvent.click(within(itemOf('bad.lua')).getByRole('button', { name: '重试' })); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		await waitFor(() => {
			// the restart op label for the error state is "retry"
			expect(logMessages().some(m => m === '已重试脚本: bad.lua')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});
		expect(get(scripts)[0].state).toBe('running');
	});

	it('bulk ops with no target hint; partial failure gives a 1/2 warning', async () => {
		scripts.set([makeScript('stopped-one', 'stopped')]);
		render(Page);
		await fireEvent.click(screen.getByRole('button', { name: /全部暂停/ })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '没有符合条件的脚本')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});

		// two running scripts, one pause fails → bulk pause complete: 1/2 (warning)
		logs.clear();
		scripts.set([makeScript('ok', 'running'), makeScript('bad', 'running')]);
		vi.spyOn(scripts, 'pause').mockImplementation(async (id: string) => {
			if (id === 'bad') throw new Error('refused');
		});
		await fireEvent.click(screen.getByRole('button', { name: /全部暂停/ })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '批量暂停完成: 1/2')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});
		expect(get(logs).find(e => e.message === '批量暂停完成: 1/2')?.type).toBe('warning'); // i18n-keep
	});

	it('bulk resume and bulk stop success paths', async () => {
		scripts.set([makeScript('p1', 'paused'), makeScript('p2', 'paused'), makeScript('r1', 'running')]);
		render(Page);

		await fireEvent.click(screen.getByRole('button', { name: /全部恢复/ })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '批量恢复完成: 2/2')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});
		expect(get(scripts).every(s => s.state === 'running')).toBe(true);

		await fireEvent.click(screen.getByRole('button', { name: /全部停止/ })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '批量停止完成: 3/3')).toBe(true); // i18n-keep
		});
		expect(get(scripts).every(s => s.state === 'stopped')).toBe(true);
	});

	it('start by path: empty path prompts, disconnected errors, failure logs', async () => {
		render(Page);
		const input = screen.getByPlaceholderText('scripts/example.lua 或绝对路径') as HTMLInputElement; // i18n-keep: rendered placeholder from src/routes/scripts/+page.svelte

		// empty path (initially pre-filled with scripts/example.lua, clear it first)
		await fireEvent.input(input, { target: { value: '' } });
		await fireEvent.click(screen.getByRole('button', { name: '启动脚本' })); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		await waitFor(() => {
			expect(logMessages().some(m => m === '请输入脚本路径')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});

		// disconnected (disabled buttons are clickable in jsdom)
		logs.clear();
		await fireEvent.input(input, { target: { value: 'scripts/x.lua' } });
		await connection.disconnect();
		await fireEvent.click(screen.getByRole('button', { name: '启动脚本' })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '未连接到 runtime IPC')).toBe(true); // i18n-keep
		});

		// connected but start fails
		logs.clear();
		await connection.connect();
		vi.spyOn(scripts, 'start').mockRejectedValue(new Error('script not found'));
		await fireEvent.click(screen.getByRole('button', { name: '启动脚本' })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '启动失败: Error: script not found')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});
		// the button label resets after failure
		await waitFor(() => {
			expect(screen.getByRole('button', { name: '启动脚本' })).toBeInTheDocument(); // i18n-keep
		});
	});

	it('pressing Enter in the path input triggers start', async () => {
		render(Page);
		const input = screen.getByPlaceholderText('scripts/example.lua 或绝对路径'); // i18n-keep
		await fireEvent.input(input, { target: { value: 'scripts/enter.lua' } });
		await fireEvent.keyDown(input, { key: 'Enter' });
		await waitFor(() => {
			expect(logMessages().some(m => m === '已启动脚本: scripts/enter.lua')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});
	});

	it('list refresh and logs navigation', async () => {
		router.navigate('scripts');
		const { container } = render(Page);

		// two refresh buttons: the file-management toolbar is in .files-actions, the list toolbar in .list-toolbar
		const listRefresh = container.querySelector('.list-toolbar > .btn') as HTMLButtonElement;
		await fireEvent.click(listRefresh);
		await waitFor(() => {
			expect(logMessages().some(m => m === '脚本列表已刷新')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});

		await fireEvent.click(screen.getByRole('button', { name: '日志' })); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		expect(get(router).current).toBe('logs');
	});
});

describe('Scripts page: file management edges', () => {
	it('refreshing the file list succeeds and fails', async () => {
		const { container } = render(Page);
		await waitFor(() => {
			expect(screen.getByText('triggers.lua', { selector: '.file-name' })).toBeInTheDocument();
		});

		const filesRefresh = container.querySelector('.files-actions .btn') as HTMLButtonElement;
		await fireEvent.click(filesRefresh);
		await waitFor(() => {
			expect(logMessages().some(m => m === '脚本文件列表已刷新')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});

		vi.spyOn(scriptFiles, 'load').mockRejectedValue(new Error('fs broken'));
		await fireEvent.click(filesRefresh);
		await waitFor(() => {
			expect(logMessages().some(m => m === '刷新脚本文件失败: Error: fs broken')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});
	});

	it('re-reading a selected file removed from the list errors and shows the error panel', async () => {
		render(Page);
		await fireEvent.click(screen.getByText('triggers.lua', { selector: '.file-name' }));
		await waitFor(() => {
			expect(screen.getByText('config/triggers.lua', { selector: '.preview-path' })).toBeInTheDocument();
		});

		// the entry is gone so read misses → previewError
		scriptFiles.set([]);
		await fireEvent.click(screen.getByRole('button', { name: '重新读取' })); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		await waitFor(() => {
			expect(screen.getByText(/文件不存在/)).toBeInTheDocument(); // i18n-keep: error thrown by src/stores/script-files.ts
		});
	});

	it('creating a file with a blank path prompts on Enter; create failure logs an error', async () => {
		render(Page);
		const input = screen.getByPlaceholderText('新建文件相对路径，如 scripts/new.lua'); // i18n-keep

		await fireEvent.input(input, { target: { value: '   ' } });
		await fireEvent.keyDown(input, { key: 'Enter' });
		await waitFor(() => {
			expect(logMessages().some(m => m === '请输入新建文件的相对路径')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});

		vi.spyOn(scriptFiles, 'create').mockRejectedValue(new Error('readonly'));
		await fireEvent.input(input, { target: { value: 'scripts/denied.lua' } });
		await fireEvent.click(screen.getByRole('button', { name: '新建' })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '新建文件失败: Error: readonly')).toBe(true); // i18n-keep
		});
	});

	it('inline delete button confirms with keyboard Enter; delete failure logs an error', async () => {
		render(Page);
		await waitFor(() => {
			expect(screen.getByText('triggers.lua', { selector: '.file-name' })).toBeInTheDocument();
		});
		const row = screen.getByText('triggers.lua', { selector: '.file-name' }).closest('.file-row') as HTMLElement;
		const inlineDelete = within(row).getByText('删'); // i18n-keep

		// the first Enter arms the confirm
		await fireEvent.keyDown(inlineDelete, { key: 'Enter' });
		await waitFor(() => {
			expect(within(row).getByText('确认')).toBeInTheDocument(); // i18n-keep
		});

		vi.spyOn(scriptFiles, 'removeDev').mockRejectedValue(new Error('locked'));
		await fireEvent.keyDown(within(row).getByText('确认'), { key: ' ' }); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '删除文件失败: Error: locked')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});
	});

	it('deleting the current file from the preview panel clears it back to the empty state', async () => {
		render(Page);
		await fireEvent.click(screen.getByText('example.lua', { selector: '.file-name' }));
		await waitFor(() => {
			expect(screen.getByText('scripts/example.lua', { selector: '.preview-path' })).toBeInTheDocument();
		});

		await fireEvent.click(screen.getByRole('button', { name: '删除' })); // i18n-keep
		await fireEvent.click(screen.getByRole('button', { name: '确认删除' })); // i18n-keep
		await waitFor(() => {
			expect(screen.getByText('未选择文件')).toBeInTheDocument(); // i18n-keep: rendered empty-state text from src/routes/scripts/+page.svelte
		});
	});

	it('shows a truncation hint when a directory has too many entries', async () => {
		render(Page);
		await waitFor(() => {
			expect(screen.getByText('triggers.lua', { selector: '.file-name' })).toBeInTheDocument();
		});
		scriptFiles.set([
			{ path: 'a.lua', name: 'a.lua', is_dir: false, size: 1, modified: 0 },
		], true);
		await waitFor(() => {
			expect(screen.getByText('目录条目过多，列表已截断')).toBeInTheDocument(); // i18n-keep: rendered truncation hint from src/routes/scripts/+page.svelte
		});
	});

	it('modified-time display: 0 is -, recent is "just now", others localized', async () => {
		render(Page);
		scriptFiles.set([
			{ path: 'zero.lua', name: 'zero.lua', is_dir: false, size: 1, modified: 0 },
			{ path: 'now.lua', name: 'now.lua', is_dir: false, size: 1, modified: Date.now() },
			{ path: 'old.lua', name: 'old.lua', is_dir: false, size: 1, modified: Date.now() - 3_600_000 },
		]);
		await waitFor(() => {
			expect(screen.getByText('now.lua', { selector: '.file-name' })).toBeInTheDocument();
		});
		const metaOf = (name: string) =>
			(screen.getByText(name, { selector: '.file-name' }).closest('.file-row') as HTMLElement)
				.querySelector('.file-meta')!.textContent || '';
		// the page's nowTick runs each second; wait for the first tick so the "just now" check applies
		await waitFor(() => {
			expect(metaOf('now.lua')).toContain('刚刚'); // i18n-keep: rendered text from src/routes/scripts/+page.svelte
		}, { timeout: 2500 });
		expect(metaOf('old.lua')).not.toContain('刚刚'); // i18n-keep
		expect(metaOf('old.lua')).toMatch(/, \d{1,2}:\d{2}/);
		// modified=0 → '-' (formatModified's falsy branch)
		expect(metaOf('zero.lua')).toContain('-');
		expect(metaOf('zero.lua')).not.toContain('刚刚'); // i18n-keep
	});
});

describe('Scripts page: root directory switching', () => {
	it('prompt input switches the root and writes a log', async () => {
		render(Page);
		await waitFor(() => {
			expect(screen.getByText('/dev/demo/scripts-root')).toBeInTheDocument();
		});

		const prompt = vi.fn(() => '/custom/root');
		vi.stubGlobal('prompt', prompt);
		await fireEvent.click(screen.getByRole('button', { name: '更改目录' })); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		await waitFor(() => {
			expect(screen.getByText('/custom/root')).toBeInTheDocument();
		});
		expect(logMessages().some(m => m === '脚本根目录已切换: /custom/root')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		vi.unstubAllGlobals();
	});

	it('canceling prompt leaves the root unchanged; an empty string restores the default', async () => {
		render(Page);
		await waitFor(() => {
			expect(screen.getByText('/dev/demo/scripts-root')).toBeInTheDocument();
		});

		vi.stubGlobal('prompt', vi.fn(() => null));
		await fireEvent.click(screen.getByRole('button', { name: '更改目录' })); // i18n-keep
		await new Promise(r => setTimeout(r, 50));
		expect(screen.getByText('/dev/demo/scripts-root')).toBeInTheDocument();

		vi.stubGlobal('prompt', vi.fn(() => '   '));
		await fireEvent.click(screen.getByRole('button', { name: '更改目录' })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '脚本根目录已切换: /dev/demo/scripts-root')).toBe(true); // i18n-keep
		});
		vi.unstubAllGlobals();
	});

	it('setting the root failure logs an error', async () => {
		render(Page);
		await waitFor(() => {
			expect(screen.getByText('/dev/demo/scripts-root')).toBeInTheDocument();
		});

		vi.stubGlobal('prompt', vi.fn(() => '/denied'));
		vi.spyOn(scriptFiles, 'setRoot').mockRejectedValue(new Error('no access'));
		await fireEvent.click(screen.getByRole('button', { name: '更改目录' })); // i18n-keep
		await waitFor(() => {
			expect(logMessages().some(m => m === '设置脚本根目录失败: Error: no access')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});
		vi.unstubAllGlobals();
	});
});
