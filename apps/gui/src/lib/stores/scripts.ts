import { writable } from 'svelte/store';

export type ScriptState = 'loaded' | 'running' | 'paused' | 'stopped' | 'error' | 'unknown';

export interface ScriptInfo {
	id: string;
	name: string;
	path: string;
	size: number;
	is_running: boolean;
	/** Runtime script state (is_running is derived from this) */
	state: ScriptState;
	error: string;
	/** Timestamp of the most recent load (epoch milliseconds) */
	loaded_at: number;
}

function normalizeScript(input: any): ScriptInfo {
	const state = String(input?.state || '').toLowerCase() as ScriptState;
	const known: ScriptState[] = ['loaded', 'running', 'paused', 'stopped', 'error'];
	const safeState: ScriptState = known.includes(state) ? state : 'unknown';
	return {
		id: String(input?.id || ''),
		name: String(input?.name || input?.path || ''),
		path: String(input?.path || ''),
		size: Number(input?.size || 0),
		is_running: safeState === 'running',
		state: safeState,
		error: String(input?.error || ''),
		loaded_at: Number(input?.loaded_at || input?.loadedAt || 0),
	};
}

function createScriptsStore() {
	const store = writable<ScriptInfo[]>([]);
	const invoke = (window as any).__TAURI_INVOKE__;

	/// Local state transitions simulated in dev mode
	function devSetState(id: string, state: ScriptState) {
		store.update(items => items.map(script => (
			script.id === id
				? { ...script, state, is_running: state === 'running' }
				: script
		)));
	}

	return {
		subscribe: store.subscribe,
		set(scripts: ScriptInfo[]) {
			store.set(scripts.map(normalizeScript));
		},
		async load() {
			if (!invoke) return;
			try {
				const scripts = await invoke('get_scripts');
				store.set((scripts || []).map(normalizeScript));
			} catch { /* ignore */ }
		},
		async start(id: string, path?: string) {
			if (!invoke) {
				devSetState(id, 'running');
				return;
			}
			await invoke('start_script', { id, path });
			await this.load();
		},
		async stop(scriptId: string) {
			if (!invoke) {
				devSetState(scriptId, 'stopped');
				return;
			}
			await invoke('stop_script', { scriptId });
			await this.load();
		},
		async pause(scriptId: string) {
			if (!invoke) {
				devSetState(scriptId, 'paused');
				return;
			}
			await invoke('pause_script', { scriptId });
			await this.load();
		},
		async resume(scriptId: string) {
			if (!invoke) {
				devSetState(scriptId, 'running');
				return;
			}
			await invoke('resume_script', { scriptId });
			await this.load();
		},
		async restart(scriptId: string) {
			if (!invoke) {
				devSetState(scriptId, 'running');
				return;
			}
			await invoke('restart_script', { scriptId });
			await this.load();
		},
		async unload(scriptId: string) {
			if (!invoke) {
				store.update(items => items.filter(script => script.id !== scriptId));
				return;
			}
			await invoke('unload_script', { scriptId });
			await this.load();
		},
		/// Driven by the runtime script.state_changed event: low-latency update of a single script state.
		/// If no id matches (event arrives before the list is loaded), ignore it; the next load will reconcile.
		applyState(id: string, state: string, error?: string) {
			const normalized = String(state || '').toLowerCase() as ScriptState;
			const known: ScriptState[] = ['loaded', 'running', 'paused', 'stopped', 'error'];
			if (!known.includes(normalized)) return false;
			let matched = false;
			store.update(items => items.map(script => {
				if (script.id !== id) return script;
				matched = true;
				return {
					...script,
					state: normalized,
					is_running: normalized === 'running',
					error: error !== undefined ? error : script.error,
				};
			}));
			return matched;
		},
		loadDevData() {
			store.set([
				{ id: 'example', name: 'example.lua', path: 'scripts/example.lua', size: 1024, is_running: true, state: 'running', error: '', loaded_at: Date.now() - 83_000 },
				{ id: 'test', name: 'test.lua', path: 'scripts/test.lua', size: 512, is_running: false, state: 'stopped', error: '', loaded_at: Date.now() - 3_600_000 },
			]);
		},
	};
}

export const scripts = createScriptsStore();
