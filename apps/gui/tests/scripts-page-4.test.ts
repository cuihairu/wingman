import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, within, fireEvent, waitFor } from '@testing-library/svelte';
import Page from '../src/routes/scripts/+page.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';
import { scripts, type ScriptInfo } from '$lib/stores/scripts';
import { scriptFiles } from '$lib/stores/script-files';

/**
 * Scripts page, group 4: pause/resume/restart operation chain, path edges
 * (no directory / empty path), error-state styling, hiding size for
 * zero-size scripts. Bulk operations and file management are in
 * scripts-page-2 / scripts-page-3.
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

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	scripts.set([]);
	logs.clear();
	await scriptFiles.setRoot('');
	scriptFiles.set([]);
	await connection.connect();
});

afterEach(() => {
	vi.restoreAllMocks();
});

describe('Scripts page: pause/resume/restart chain', () => {
	it('a running script can be paused, then resumed and restarted', async () => {
		scripts.set([makeScript('run', 'running')]);
		render(Page);

		// pause (success log + state change)
		await fireEvent.click(within(itemOf('run.lua')).getByRole('button', { name: '暂停' })); // i18n-keep: rendered button label from src/routes/scripts/+page.svelte
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'success' && e.message === '已暂停脚本: run.lua')).toBe(true); // i18n-keep: log message produced by src/routes/scripts/+page.svelte
		});
		await waitFor(() => {
			expect(get(scripts)[0].state).toBe('paused');
		});

		// resume
		await fireEvent.click(within(itemOf('run.lua')).getByRole('button', { name: '恢复' })); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'success' && e.message === '已恢复脚本: run.lua')).toBe(true); // i18n-keep
		});

		// restart (directly supported for running entries)
		await fireEvent.click(within(itemOf('run.lua')).getByRole('button', { name: '重启' })); // i18n-keep
		await waitFor(() => {
			expect(get(logs).some(e => e.type === 'success' && e.message === '已重启脚本: run.lua')).toBe(true); // i18n-keep
		});
		expect(get(scripts)[0].state).toBe('running');
	});
});

describe('Scripts page: path and state rendering edges', () => {
	it('a path with no directory shows the current directory (.) as the parent', async () => {
		scripts.set([{ ...makeScript('flat', 'stopped'), path: 'flat.lua' }]);
		render(Page);
		// parentPath('flat.lua') = '.' → meta shows ./flat.lua
		expect(screen.getByText('./flat.lua')).toBeInTheDocument();
	});

	it('an empty-path script shows ./ and the ID', async () => {
		scripts.set([{ ...makeScript('nop', 'stopped'), path: '', name: 'nop' }]);
		render(Page);
		expect(screen.getByText('./')).toBeInTheDocument();
		expect(screen.getByText('ID nop')).toBeInTheDocument();
	});

	it('error-state scripts get the error style; size 0 hides the volume', async () => {
		scripts.set([
			makeScript('bad', 'error', { error: 'boom', size: 0 }),
			makeScript('ok', 'stopped'),
		]);
		render(Page);

		const badItem = itemOf('bad.lua');
		expect(badItem.className).toContain('error');
		expect(within(badItem).getByText('boom')).toBeInTheDocument();
		// size 0: no volume text; a normal script shows 1.0 KB
		expect(within(badItem).queryByText(/KB/)).not.toBeInTheDocument();
		expect(within(itemOf('ok.lua')).getByText(/1\.0 KB/)).toBeInTheDocument();
	});
});
