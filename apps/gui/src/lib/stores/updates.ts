import { writable } from 'svelte/store';
import { logs } from './logs';

/// Auto-update state and actions (wraps Tauri commands → runtime update RPC).
///
/// Two sources of state:
/// 1. refresh() on page entry (get_update_status, reads the poller's current state);
/// 2. update.status_changed events pushed via events.drain after a periodic runtime poll or
///    a manual trigger completes → applyStatus() (payload is the full UpdateStatus).
///
/// update.check / update.download are asynchronous triggers: the actual work runs on the
/// runtime's worker thread, and the result is sent back later via an event; this store
/// does not poll to wait for it.

export interface UpdateManifest {
	version: string;
	url: string;
	sha256: string;
	size: number;
	notes: string;
	mandatory: boolean;
	fileName: string;
}

export interface UpdateStatus {
	enabled: boolean;
	available: boolean;
	downloading: boolean;
	downloaded: boolean;
	localVersion: string;
	candidate: UpdateManifest;
	downloadPath: string;
	lastCheckMs: number;
	lastError: string;
}

function defaultManifest(): UpdateManifest {
	return { version: '', url: '', sha256: '', size: 0, notes: '', mandatory: false, fileName: '' };
}

function defaultStatus(): UpdateStatus {
	return {
		enabled: false,
		available: false,
		downloading: false,
		downloaded: false,
		localVersion: '',
		candidate: defaultManifest(),
		downloadPath: '',
		lastCheckMs: 0,
		lastError: '',
	};
}

/// Shallow-merge state from events/API responses; ignore null or non-object payloads.
function merge(payload: unknown): UpdateStatus | null {
	if (payload === null || typeof payload !== 'object') return null;
	return { ...defaultStatus(), ...(payload as Partial<UpdateStatus>) };
}

function createUpdatesStore() {
	const invoke = (window as any).__TAURI_INVOKE__;
	const store = writable<UpdateStatus>(defaultStatus());

	// Latest snapshot, used to detect "state transitions" when events arrive, so log output is not flooded
	let cached: UpdateStatus = defaultStatus();
	store.subscribe(v => { cached = v; });
	const storeValue = () => cached;

	const refresh = async () => {
		if (!invoke) return;
		try {
			const status = (await invoke('get_update_status')) as UpdateStatus;
			if (status) store.set(merge(status) ?? defaultStatus());
		} catch { /* ignore */ }
	};

	/** Callback for the runtime → GUI event stream (update.status_changed): payload is the UpdateStatus */
	const applyStatus = (payload: unknown) => {
		const merged = merge(payload);
		if (!merged) return;
		// Log only at key state transitions, to avoid flooding from repeated polling-cycle events
		const prev = storeValue();
		if (merged.available && !prev.available) {
			logs.add(`发现新版本 ${merged.candidate.version}`, 'success'); // i18n-keep
		} else if (merged.downloading && !prev.downloading) {
			logs.add(`正在下载更新 ${merged.candidate.version}`, 'info'); // i18n-keep
		} else if (merged.downloaded && !prev.downloaded) {
			logs.add(`更新已就绪: ${merged.downloadPath}`, 'success'); // i18n-keep
		} else if (merged.lastError && merged.lastError !== prev.lastError) {
			logs.add(merged.lastError, 'error');
		}
		store.set(merged);
	};

	return {
		subscribe: store.subscribe,
		refresh,
		applyStatus,
		async check() {
			if (!invoke) return;
			try {
				logs.add('正在检查更新…', 'info'); // i18n-keep
				const result = (await invoke('check_update')) as { status?: UpdateStatus } | null;
				if (result?.status) store.set(merge(result.status) ?? defaultStatus());
			} catch (e: any) {
				logs.add(`检查更新失败: ${e}`, 'error'); // i18n-keep
			}
		},
		async download() {
			if (!invoke) return;
			try {
				logs.add(`开始下载更新 ${storeValue().candidate.version}`, 'info'); // i18n-keep
				const result = (await invoke('download_update')) as { status?: UpdateStatus } | null;
				if (result?.status) store.set(merge(result.status) ?? defaultStatus());
			} catch (e: any) {
				logs.add(`下载更新失败: ${e}`, 'error'); // i18n-keep
			}
		},
	};
}

export const updates = createUpdatesStore();
