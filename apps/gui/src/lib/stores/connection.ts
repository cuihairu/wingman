import { writable, get } from 'svelte/store';
import { settings } from './settings';
import { logs } from './logs';

/// Local IPC link state machine:
/// disconnected (initial/manual disconnect) → connecting → connected
/// connected → error (heartbeat failure) → reconnecting → connecting → ...
export type IpcLinkState = 'disconnected' | 'connecting' | 'connected' | 'reconnecting' | 'error';

interface RemoteLinkState {
	state: 'connected' | 'connecting' | 'disconnected' | 'reconnecting' | 'error';
	message: string;
}

export interface IpcStatus {
	/** Current link state */
	state: IpcLinkState;
	/** Most recent error/status description (empty string means no issue) */
	message: string;
	/** Consecutive automatic reconnect attempts (reset to zero after a successful connection) */
	attempts: number;
	lastErrorAt: number | null;
	lastConnectedAt: number | null;
}

interface ConnectionState {
	connected: boolean;
	version: string;
	paused: boolean;
	ipcEndpoint: string;
	/** Details of the local runtime IPC link */
	ipc: IpcStatus;
	/** runtime → Go server remote link state (from both events and heartbeats) */
	remote: RemoteLinkState | null;
	/** State from the runtime's perspective (from system.getStatus; null on older runtimes) */
	runtimeView: { ipcClientConnected: boolean | null };
}

export interface SystemStatus {
	server: string;
	version: string;
	uptime: number;
	running_scripts: number;
	paused: boolean;
	/** runtime → Go server remote link (provided by newer runtimes; absent on older versions) */
	remote_connected?: boolean;
	remote_state?: string;
	/** Runtime perspective: whether the local IPC client (this GUI) is online */
	ipc_client_connected?: boolean;
	mode?: number;
}

/// Automatic reconnect backoff parameters: exponential backoff starting at 1s, capped at 30s
const RECONNECT_BASE_DELAY_MS = 1000;
const RECONNECT_MAX_DELAY_MS = 30000;
/// Reconnect failure logging cadence: log the 1st failure and every 5th after that, to avoid flooding
const RECONNECT_LOG_INTERVAL = 5;

function errorMessage(error: unknown): string {
	if (error instanceof Error) return error.message;
	return String(error);
}

function createConnectionStore() {
	const store = writable<ConnectionState>({
		connected: false,
		version: '-',
		paused: false,
		ipcEndpoint: 'wingman',
		ipc: {
			state: 'disconnected',
			message: '',
			attempts: 0,
			lastErrorAt: null,
			lastConnectedAt: null,
		},
		remote: null,
		runtimeView: { ipcClientConnected: null },
	});
	let currentState: ConnectionState = {
		connected: false,
		version: '-',
		paused: false,
		ipcEndpoint: 'wingman',
		ipc: {
			state: 'disconnected',
			message: '',
			attempts: 0,
			lastErrorAt: null,
			lastConnectedAt: null,
		},
		remote: null,
		runtimeView: { ipcClientConnected: null },
	};

	store.subscribe(value => {
		currentState = value;
	});

	const invoke = (window as any).__TAURI_INVOKE__;

	// ---- Automatic reconnect scheduler (closure state) ----
	let reconnectTimer: ReturnType<typeof setTimeout> | null = null;
	let reconnectAttempt = 0;
	let manualDisconnect = false;
	let connectPromise: Promise<void> | null = null;
	let reconnectedHook: (() => Promise<void>) | null = null;

	/** Merge remote link and runtime-view state from system.getStatus (event-driven supplement, fixes stale badges) */
	function mergeRemoteFromStatus(status: SystemStatus) {
		store.update(s => ({
			...s,
			...(status.remote_state
				? {
					remote: {
						state: status.remote_state as RemoteLinkState['state'],
						message: s.remote?.message || '',
					} as RemoteLinkState,
				}
				: {}),
			runtimeView: {
				ipcClientConnected:
					typeof status.ipc_client_connected === 'boolean'
						? status.ipc_client_connected
						: null,
			},
		}));
	}

	function patchIpc(patch: Partial<IpcStatus>) {
		store.update(s => {
			const ipc = { ...s.ipc, ...patch };
			return { ...s, ipc, connected: ipc.state === 'connected' };
		});
	}

	function clearReconnectTimer() {
		if (reconnectTimer !== null) {
			clearTimeout(reconnectTimer);
			reconnectTimer = null;
		}
	}

	function reconnectDelayMs(attempt: number): number {
		return Math.min(RECONNECT_BASE_DELAY_MS * 2 ** attempt, RECONNECT_MAX_DELAY_MS);
	}

	/** Inject the data-reload logic to run after a successful reconnect (called once at app startup) */
	function onReconnected(hook: () => Promise<void>) {
		reconnectedHook = hook;
	}

	/** Schedule one automatic reconnect; skip if already scheduled, manually disconnected, or disabled in settings */
	function scheduleReconnect() {
		if (!invoke || manualDisconnect || reconnectTimer !== null) return;
		if (!get(settings).autoReconnect) return;

		const delay = reconnectDelayMs(reconnectAttempt);
		reconnectAttempt += 1;
		patchIpc({ state: 'reconnecting', attempts: reconnectAttempt });
		reconnectTimer = setTimeout(() => {
			reconnectTimer = null;
			void attemptReconnect();
		}, delay);
	}

	async function attemptReconnect(): Promise<void> {
		try {
			await connect(get(settings).ipcEndpoint);
		} catch {
			if (reconnectAttempt === 1 || reconnectAttempt % RECONNECT_LOG_INTERVAL === 0) {
				logs.add(
					`自动重连失败（第 ${reconnectAttempt} 次）: ${currentState.ipc.message}`, // i18n-keep
					'warning'
				);
			}
			scheduleReconnect();
		}
	}

	/** Heartbeat failure: mark as disconnected, record the error, and schedule an automatic reconnect */
	function handleConnectionLost(error: unknown) {
		patchIpc({
			state: 'error',
			message: errorMessage(error),
			lastErrorAt: Date.now(),
		});
		// After an IPC disconnect the runtime's remote link state is unknown; clear it to avoid a misleading stale badge
		store.update(s => ({ ...s, remote: null }));
		scheduleReconnect();
	}

	async function doConnect(endpoint?: string): Promise<void> {
		if (!invoke) {
			// Development mode: no Tauri invoke available, so just simulate a connected state
			patchIpc({
				state: 'connected',
				message: '',
				attempts: 0,
				lastConnectedAt: Date.now(),
			});
			store.update(s => ({
				...s,
				version: s.version === '-' ? 'wingman 0.1.0 (dev)' : s.version,
			}));
			return;
		}

		const ipcEndpoint = endpoint || get(settings).ipcEndpoint || 'wingman';
		clearReconnectTimer();
		manualDisconnect = false;
		patchIpc({ state: 'connecting', message: '' });

		try {
			await invoke('connect_ipc', { endpoint: ipcEndpoint });
			const status = await invoke('get_system_status') as SystemStatus;
			reconnectAttempt = 0;
			patchIpc({
				state: 'connected',
				message: '',
				attempts: 0,
				lastConnectedAt: Date.now(),
			});
			store.update(s => ({
				...s,
				ipcEndpoint,
				version: status.version || s.version,
				paused: status.paused,
			}));
			mergeRemoteFromStatus(status);
			await refreshEndpoint();
			if (reconnectedHook) {
				try {
					await reconnectedHook();
				} catch (hookError) {
					logs.add(`连接后数据加载失败: ${errorMessage(hookError)}`, 'warning'); // i18n-keep
				}
			}
		} catch (error) {
			patchIpc({
				state: 'error',
				message: errorMessage(error),
				lastErrorAt: Date.now(),
			});
			throw error;
		}
	}

	async function connect(endpoint?: string): Promise<void> {
		if (connectPromise) return connectPromise;
		connectPromise = doConnect(endpoint).finally(() => {
			connectPromise = null;
		});
		return connectPromise;
	}

	/** Read the actually resolved IPC endpoint from the Rust side after a successful connection (e.g. the full unix socket path) */
	async function refreshEndpoint(): Promise<void> {
		/* istanbul ignore next -- only called from the invoke branch of doConnect */
		if (!invoke) return;
		try {
			const state = await invoke('get_ipc_state') as { connected: boolean; endpoint: string };
			if (state.connected) {
				store.update(s => ({ ...s, ipcEndpoint: state.endpoint }));
			}
		} catch {
			// Diagnostic information only; failure can be ignored
		}
	}

	return {
		subscribe: store.subscribe,
		onReconnected,
		scheduleReconnect,
		setRemoteState(state: RemoteLinkState['state'], message: string) {
			store.update(s => ({ ...s, remote: { state, message } }));
		},
		async connect(endpoint?: string) {
			await connect(endpoint);
		},
		/** Manual retry: clear the backoff counter and manual-disconnect flag, then connect immediately */
		async retryNow() {
			clearReconnectTimer();
			reconnectAttempt = 0;
			manualDisconnect = false;
			await connect();
		},
		async disconnect() {
			clearReconnectTimer();
			reconnectAttempt = 0;
			manualDisconnect = true;
			if (invoke) {
				try {
					await invoke('disconnect_ipc');
				} catch {
					// A failed explicit disconnect must not block state reset
				}
			}
			patchIpc({ state: 'disconnected', message: '', attempts: 0 });
		},
		async togglePause() {
			if (!invoke) {
				store.update(s => ({ ...s, paused: !s.paused }));
				return;
			}
			const paused = await invoke('toggle_pause');
			store.update(s => ({ ...s, paused }));
		},
		async stopAll() {
			if (!invoke) return 0;
			const stopped = await invoke('stop_all');
			store.update(s => ({ ...s, paused: false }));
			return Number(stopped || 0);
		},
		async startActiveProfile() {
			if (!invoke) return 0;
			const started = await invoke('start_active_profile_scripts');
			store.update(s => ({ ...s, paused: false }));
			return Array.isArray(started) ? started.length : 0;
		},
		async stopActiveProfile() {
			if (!invoke) return 0;
			const stopped = await invoke('stop_active_profile_scripts');
			store.update(s => ({ ...s, paused: false }));
			return Number(stopped || 0);
		},
		async refresh(): Promise<SystemStatus | null> {
			if (!invoke) {
				return {
					server: 'wingman',
					version: 'wingman 0.1.0 (dev)',
					uptime: 0,
					running_scripts: 0,
					paused: currentState.paused,
				};
			}
			try {
				const status = await invoke('get_system_status') as SystemStatus;
				store.update(s => ({
					...s,
					version: status.version || s.version,
					paused: status.paused,
				}));
				mergeRemoteFromStatus(status);
				return status;
			} catch (error) {
				handleConnectionLost(error);
				return null;
			}
		},
	};
}

export const connection = createConnectionStore();
