import { writable } from 'svelte/store';

/// Script file entry (aligned with ScriptFileEntry in Rust commands/script_files.rs)
export interface ScriptFileEntry {
	/** Path relative to the scripts root (forward slashes) */
	path: string;
	name: string;
	is_dir: boolean;
	size: number;
	/** Last modification time (epoch milliseconds) */
	modified: number;
}

export interface ScriptFileList {
	entries: ScriptFileEntry[];
	truncated: boolean;
}

export interface ScriptFileContent {
	path: string;
	content: string;
	size: number;
	modified: number;
}

export interface ScriptsRootInfo {
	root: string;
	/** setting (persisted in the UI) / env / default */
	source: string;
}

function normalizeEntry(input: any): ScriptFileEntry {
	return {
		path: String(input?.path || ''),
		name: String(input?.name || input?.path || ''),
		is_dir: Boolean(input?.is_dir),
		size: Number(input?.size || 0),
		modified: Number(input?.modified || 0),
	};
}

function normalizeRoot(input: any): ScriptsRootInfo {
	return {
		root: String(input?.root || ''),
		source: String(input?.source || 'default'),
	};
}

function createScriptFilesStore() {
	const entries = writable<ScriptFileEntry[]>([]);
	const truncated = writable(false);
	const root = writable<ScriptsRootInfo>({ root: '', source: 'default' });
	const selected = writable<string | null>(null);
	const loading = writable(false);
	const invoke = (window as any).__TAURI_INVOKE__;

	/// Demo entries for dev (browser) mode: keep the page interactive even without Tauri.
	/// The root is not overridden here — root is managed by loadRoot/setRoot; load only refreshes entries.
	function devData() {
		entries.set([
			{ path: 'config', name: 'config', is_dir: true, size: 0, modified: Date.now() - 86_400_000 },
			{ path: 'config/triggers.lua', name: 'triggers.lua', is_dir: false, size: 812, modified: Date.now() - 3_600_000 },
			{ path: 'scripts', name: 'scripts', is_dir: true, size: 0, modified: Date.now() - 7_200_000 },
			{ path: 'scripts/example.lua', name: 'example.lua', is_dir: false, size: 1024, modified: Date.now() - 7_200_000 },
			{ path: 'scripts/example.py', name: 'example.py', is_dir: false, size: 512, modified: Date.now() - 172_800_000 },
		]);
		truncated.set(false);
		loading.set(false);
	}

	/// Local upsert of an entry in dev mode (no real filesystem)
	function devUpsert(path: string) {
		entries.update(items => {
			if (items.some(item => item.path === path)) return items;
			const name = path.split('/').filter(Boolean).pop() || path;
			return [...items, { path, name, is_dir: false, size: 0, modified: Date.now() }];
		});
	}

	/// Current root value (synchronous snapshot read)
	function currentRoot(): string {
		let value = '';
		root.subscribe(r => { value = r.root; })();
		return value;
	}

	return {
		/// Per-slice subscribe functions (composite shape): scriptFiles.subscribe.entries / root / selected / loading / truncated
		subscribe: {
			entries: entries.subscribe,
			truncated: truncated.subscribe,
			root: root.subscribe,
			selected: selected.subscribe,
			loading: loading.subscribe,
		},
		/** Directly inject entries (for tests/dev) */
		set(list: ScriptFileEntry[], isTruncated = false) {
			entries.set(list.map(normalizeEntry));
			truncated.set(isTruncated);
		},
		setSelected(path: string | null) {
			selected.set(path);
		},
		currentRoot,
		/// Refresh the scripts root info; in dev mode, fill in a demo root
		async loadRoot() {
			if (!invoke) {
				if (!currentRoot()) {
					root.set({ root: '/dev/demo/scripts-root', source: 'default' });
				}
				return;
			}
			try {
				const info = await invoke('get_scripts_root');
				root.set(normalizeRoot(info));
			} catch { /* ignore */ }
		},
		/// Change the scripts root (pass empty to restore the default), then reload the list and clear the selection
		async setRoot(path: string) {
			if (!invoke) {
				root.set({ root: path || '/dev/demo/scripts-root', source: path ? 'setting' : 'default' });
				selected.set(null);
				await this.load();
				return;
			}
			const info = await invoke('set_scripts_root', { path });
			root.set(normalizeRoot(info));
			selected.set(null);
			await this.load();
		},
		/// List script files (recursive); in dev mode, fill in demo data
		async load(subDir?: string) {
			if (!invoke) {
				devData();
				return;
			}
			loading.set(true);
			try {
				const list: ScriptFileList = await invoke('list_script_files', { subDir: subDir ?? null });
				entries.set((list?.entries || []).map(normalizeEntry));
				truncated.set(Boolean(list?.truncated));
			} finally {
				loading.set(false);
			}
		},
		async read(path: string): Promise<ScriptFileContent> {
			if (!invoke) {
				let items: ScriptFileEntry[] = [];
				entries.subscribe(state => { items = state; })();
				const match = items.find(item => item.path === path);
				if (!match || match.is_dir) throw new Error('文件不存在'); // i18n-keep
				return {
					path,
					content: `-- dev 预览: ${path}\n${match.name} (${match.size} B)\n`, // i18n-keep
					size: match.size,
					modified: match.modified,
				};
			}
			return (await invoke('read_script_file', { path })) as ScriptFileContent;
		},
		/// Create an empty file
		async create(path: string) {
			if (!invoke) {
				devUpsert(path);
				return;
			}
			await invoke('write_script_file', { path, content: '' });
			await this.load();
		},
		async write(path: string, content: string) {
			if (!invoke) {
				devUpsert(path);
				return;
			}
			await invoke('write_script_file', { path, content });
			await this.load();
		},
		/// After deletion: clear the selection if the deleted path was selected
		async remove(path: string) {
			await invoke('delete_script_file', { path });
			selected.update(current => (current === path ? null : current));
			await this.load();
		},
		/// Local delete for dev mode (page smoke test without Tauri); invoke path delegates to remove
		async removeDev(path: string) {
			if (!invoke) {
				entries.update(items => items.filter(item => item.path !== path));
				selected.update(current => (current === path ? null : current));
				return;
			}
			await this.remove(path);
		},
	};
}

export const scriptFiles = createScriptFilesStore();
