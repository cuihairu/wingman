import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';

type ScriptsStore = Awaited<typeof import('$lib/stores/scripts')>['scripts'];

const INVOKE_KEY = '__TAURI_INVOKE__';

/// Build a raw script object from the runtime side (not normalized)
function raw(id: string, state = 'stopped', extra: Record<string, unknown> = {}) {
	return {
		id,
		name: `${id}.lua`,
		path: `scripts/${id}.lua`,
		size: 1024,
		state,
		error: '',
		loaded_at: 1000,
		...extra,
	};
}

/// Reload the store module so __TAURI_INVOKE__ takes effect at module evaluation
async function freshStore(): Promise<ScriptsStore> {
	vi.resetModules();
	const mod = await import('$lib/stores/scripts');
	return mod.scripts;
}

describe('scripts store (dev mode, no __TAURI_INVOKE__)', () => {
	let store: ScriptsStore;

	beforeEach(async () => {
		delete (window as any)[INVOKE_KEY];
		store = await freshStore();
	});

	describe('set() normalization', () => {
		it('unknown/missing state falls back to unknown; is_running derives from state rather than trusting input', () => {
			store.set([
				raw('a', 'RUNNING', { is_running: false }),
				raw('b', 'bogus', { is_running: true }),
				{ id: 'c' },
			]);
			const list = get(store);
			expect(list[0]).toMatchObject({ id: 'a', state: 'running', is_running: true });
			expect(list[1]).toMatchObject({ state: 'unknown', is_running: false });
			expect(list[2]).toMatchObject({
				name: '',
				path: '',
				size: 0,
				error: '',
				loaded_at: 0,
				state: 'unknown',
				is_running: false,
			});
		});

		it('name falls back to path when missing; loaded_at accepts the camelCase loadedAt', () => {
			store.set([{ id: 'x', path: 'scripts/x.lua', state: 'stopped', loadedAt: 456 }]);
			expect(get(store)[0]).toMatchObject({ name: 'scripts/x.lua', loaded_at: 456 });
		});
	});

	describe('lifecycle operations (local state toggling)', () => {
		it('start/pause/resume/restart/stop toggle state and sync derived is_running', async () => {
			store.set([raw('a', 'stopped')]);

			await store.start('a');
			expect(get(store)[0]).toMatchObject({ state: 'running', is_running: true });

			await store.pause('a');
			expect(get(store)[0]).toMatchObject({ state: 'paused', is_running: false });

			await store.resume('a');
			expect(get(store)[0]).toMatchObject({ state: 'running', is_running: true });

			await store.restart('a');
			expect(get(store)[0]).toMatchObject({ state: 'running', is_running: true });

			await store.stop('a');
			expect(get(store)[0]).toMatchObject({ state: 'stopped', is_running: false });
		});

		it('unload removes the script from the list', async () => {
			store.set([raw('a'), raw('b')]);
			await store.unload('a');
			expect(get(store).map(s => s.id)).toEqual(['b']);
		});

		it('operating on an unloaded id leaves other scripts untouched', async () => {
			store.set([raw('a', 'running')]);
			await store.pause('missing');
			expect(get(store)[0].state).toBe('running');
		});
	});

	describe('bulk operations (store-side semantics of page bulkOp)', () => {
		it('bulk pause: only running scripts are paused', async () => {
			store.set([
				raw('r1', 'running'),
				raw('r2', 'running'),
				raw('p', 'paused'),
				raw('s', 'stopped'),
			]);
			for (const s of get(store).filter(x => x.state === 'running')) {
				await store.pause(s.id);
			}
			expect(Object.fromEntries(get(store).map(s => [s.id, s.state]))).toEqual({
				r1: 'paused',
				r2: 'paused',
				p: 'paused',
				s: 'stopped',
			});
		});

		it('bulk resume: only paused scripts resume running', async () => {
			store.set([
				raw('p1', 'paused'),
				raw('p2', 'paused'),
				raw('s', 'stopped'),
				raw('e', 'error'),
			]);
			for (const s of get(store).filter(x => x.state === 'paused')) {
				await store.resume(s.id);
			}
			expect(get(store).filter(x => x.state === 'running').map(x => x.id)).toEqual(['p1', 'p2']);
		});

		it('bulk stop: all running and paused scripts stop, others untouched', async () => {
			store.set([
				raw('r', 'running'),
				raw('p', 'paused'),
				raw('l', 'loaded'),
			]);
			for (const s of get(store).filter(x => x.state === 'running' || x.state === 'paused')) {
				await store.stop(s.id);
			}
			expect(Object.fromEntries(get(store).map(s => [s.id, s.state]))).toEqual({
				r: 'stopped',
				p: 'stopped',
				l: 'loaded',
			});
		});
	});

	describe('applyState (runtime script.state_changed event sync)', () => {
		it('on an id match, updates state, derives is_running and returns true', () => {
			store.set([raw('a', 'running')]);
			expect(store.applyState('a', 'paused')).toBe(true);
			expect(get(store)[0]).toMatchObject({ state: 'paused', is_running: false });
			expect(store.applyState('a', 'running')).toBe(true);
			expect(get(store)[0]).toMatchObject({ state: 'running', is_running: true });
		});

		it('updates the error message when the event carries error; otherwise keeps the old value', () => {
			store.set([raw('a', 'running')]);
			store.applyState('a', 'error', 'boom');
			expect(get(store)[0].error).toBe('boom');
			store.applyState('a', 'stopped');
			expect(get(store)[0].error).toBe('boom');
		});

		it('on an id mismatch (event before list load) returns false and does not mutate the list', () => {
			store.set([raw('a', 'running')]);
			expect(store.applyState('ghost', 'paused')).toBe(false);
			expect(get(store)[0].state).toBe('running');
		});

		it('invalid/unknown state strings are ignored', () => {
			store.set([raw('a', 'running')]);
			expect(store.applyState('a', 'exploded')).toBe(false);
			expect(store.applyState('a', '')).toBe(false);
			expect(get(store)[0].state).toBe('running');
		});
	});
});

describe('scripts store (invoke mode, mock __TAURI_INVOKE__)', () => {
	let store: ScriptsStore;
	let invokeMock: ReturnType<typeof vi.fn>;

	beforeEach(async () => {
		invokeMock = vi.fn();
		(window as any)[INVOKE_KEY] = invokeMock;
		store = await freshStore();
	});

	afterEach(() => {
		delete (window as any)[INVOKE_KEY];
	});

	/// Simulate the runtime backend: get_scripts returns list; other commands are recorded and return null
	function mockBackend(list: () => any[]) {
		invokeMock.mockImplementation(async (cmd: string) => {
			if (cmd === 'get_scripts') return list();
			return null;
		});
	}

	it('load() calls get_scripts and normalizes the result', async () => {
		mockBackend(() => [raw('a', 'running'), raw('b', 'bogus')]);
		await store.load();
		expect(invokeMock).toHaveBeenCalledWith('get_scripts');
		expect(get(store).map(s => s.state)).toEqual(['running', 'unknown']);
	});

	it('load() silently ignores failure and keeps the existing list', async () => {
		invokeMock.mockRejectedValue(new Error('ipc down'));
		store.set([raw('a', 'running')]);
		await expect(store.load()).resolves.toBeUndefined();
		expect(get(store)).toHaveLength(1);
		expect(get(store)[0].state).toBe('running');
	});

	it('start passes id and path and refreshes the list on success', async () => {
		mockBackend(() => [raw('a', 'running')]);
		await store.start('a', 'scripts/a.lua');
		expect(invokeMock).toHaveBeenCalledWith('start_script', { id: 'a', path: 'scripts/a.lua' });
		expect(get(store)[0].state).toBe('running');
	});

	it('pause/resume/restart pass scriptId and refresh the list', async () => {
		let state = 'running';
		invokeMock.mockImplementation(async (cmd: string) => {
			if (cmd === 'get_scripts') return [raw('a', state)];
			if (cmd === 'pause_script') state = 'paused';
			if (cmd === 'resume_script' || cmd === 'restart_script') state = 'running';
			return null;
		});

		await store.pause('a');
		expect(invokeMock).toHaveBeenCalledWith('pause_script', { scriptId: 'a' });
		expect(get(store)[0].state).toBe('paused');

		await store.resume('a');
		expect(invokeMock).toHaveBeenCalledWith('resume_script', { scriptId: 'a' });
		expect(get(store)[0].state).toBe('running');

		await store.restart('a');
		expect(invokeMock).toHaveBeenCalledWith('restart_script', { scriptId: 'a' });
		expect(get(store)[0].state).toBe('running');
	});

	it('stop passes scriptId and refreshes the list', async () => {
		let state = 'running';
		invokeMock.mockImplementation(async (cmd: string) => {
			if (cmd === 'get_scripts') return [raw('a', state)];
			if (cmd === 'stop_script') state = 'stopped';
			return null;
		});
		await store.stop('a');
		expect(invokeMock).toHaveBeenCalledWith('stop_script', { scriptId: 'a' });
		expect(get(store)[0]).toMatchObject({ state: 'stopped', is_running: false });
	});

	it('unload passes scriptId and refreshes the list', async () => {
		mockBackend(() => []);
		await store.unload('a');
		expect(invokeMock).toHaveBeenCalledWith('unload_script', { scriptId: 'a' });
		expect(get(store)).toHaveLength(0);
	});

	it('operation failure propagates upward without refreshing the list', async () => {
		invokeMock.mockImplementation(async (cmd: string) => {
			if (cmd === 'pause_script') throw new Error('runtime error');
			return [raw('a', 'running')];
		});
		await expect(store.pause('a')).rejects.toThrow('runtime error');
		expect(invokeMock.mock.calls.filter(([cmd]) => cmd === 'get_scripts')).toHaveLength(0);
	});

	it('bulk stop: calls stop_script for every active script and refetches', async () => {
		const backend = [raw('r', 'running'), raw('p', 'paused'), raw('s', 'stopped')];
		mockBackend(() => backend);
		await store.load();

		const targets = get(store).filter(s => s.state === 'running' || s.state === 'paused');
		for (const s of targets) {
			/// Simulate the runtime-side state change first so stop's internal load() sees the new state
			const idx = backend.findIndex(x => x.id === s.id);
			backend[idx] = { ...backend[idx], state: 'stopped' };
			await store.stop(s.id);
		}

		const stopCalls = invokeMock.mock.calls.filter(([cmd]) => cmd === 'stop_script');
		expect(stopCalls).toHaveLength(2);
		expect(get(store).every(s => s.state === 'stopped')).toBe(true);
	});
});
