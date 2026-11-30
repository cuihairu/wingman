import { logs, type LogEntry } from './logs';
import { triggers } from './triggers';
import { connection } from './connection';
import { scripts } from './scripts';
import { updates } from './updates';

/// Runtime event poller.
///
/// Design note: the runtime exposes buffered events via the RPC `events.drain` (log.line / trigger.fired /
/// screenshot.frame). The GUI polls these events here and dispatches them to the corresponding stores.
///
/// A pull model is used instead of push to avoid request/response frame misalignment caused by
/// an async read loop in the Rust IPC client for Windows blocking IO (see the IPC boundary
/// constraints in docs/architecture-decisions.md).
const POLL_INTERVAL_MS = 500;

type RuntimeEvent = {
	method: string;
	payload: Record<string, any>;
	timestamp: number;
};

function mapLevel(level: string | undefined): LogEntry['type'] {
	switch ((level || '').toLowerCase()) {
		case 'trace':
		case 'debug':
			return 'debug';
		case 'err':
		case 'error':
		case 'critical':
			return 'error';
		case 'warn':
		case 'warning':
			return 'warning';
		case 'info':
			return 'info';
		case 'success':
			return 'success';
		default:
			return 'info';
	}
}

function dispatch(event: RuntimeEvent) {
	switch (event.method) {
		case 'log.line': {
			const message = event.payload?.message;
			if (typeof message === 'string') {
				logs.addRuntime(message, mapLevel(event.payload?.level), event.timestamp);
			}
			break;
		}
		case 'trigger.fired': {
			const id = event.payload?.id;
			const name = event.payload?.name;
			triggers.markFired(id, name, event.timestamp);
			if (typeof name === 'string') {
				logs.addRuntime(`触发器命中: ${name}`, 'success', event.timestamp); // i18n-keep
			}
			break;
		}
		case 'script.state_changed': {
			const id = event.payload?.id;
			const state = event.payload?.state;
			if (typeof id === 'string' && typeof state === 'string') {
				// Update script state in real time (low latency; no need to wait for the next load)
				const error = typeof event.payload?.error === 'string' ? event.payload.error : undefined;
				scripts.applyState(id, state, error);
				logs.addRuntime(`脚本状态变更: ${id} → ${state}`, 'info', event.timestamp); // i18n-keep
			}
			break;
		}
		case 'script.output': {
			const id = event.payload?.id;
			const output = event.payload?.output;
			if (typeof output === 'string' && output.length > 0) {
				const prefix = typeof id === 'string' && id ? `[${id}] ` : '';
				logs.addRuntime(`${prefix}${output}`, 'info', event.timestamp);
			}
			break;
		}
		case 'connection.state_changed': {
			const state = event.payload?.state;
			const message = event.payload?.message;
			if (typeof state === 'string') {
				const msg = typeof message === 'string' ? message : '';
				connection.setRemoteState(state as any, msg);
				const level = state === 'connected' ? 'success' : state === 'error' ? 'error' : 'info';
				logs.addRuntime(`远程连接: ${state}${msg ? ' — ' + msg : ''}`, level as any, event.timestamp); // i18n-keep
			}
			break;
		}
		// Local IPC client connect/disconnect from the runtime's perspective (diagnostic: confirms the runtime detects GUI session changes)
		case 'connection.ipc_client': {
			const state = event.payload?.state;
			if (typeof state === 'string') {
				const level = state === 'connected' ? 'success' : 'warning';
				logs.addRuntime(`runtime IPC 客户端${state === 'connected' ? '上线' : '下线'}`, level as any, event.timestamp); // i18n-keep
			}
			break;
		}
		// screenshot.frame reserved: the runtime-side ScreenshotReporter is not wired up yet
		case 'screenshot.frame':
			break;
		// Update status change: payload is the full UpdateStatus (sent back by the runtime over the
		// event stream after a periodic update poll or a manual check/download completes)
		case 'update.status_changed': {
			updates.applyStatus(event.payload);
			break;
		}
		// Update status change: payload is the full UpdateStatus (sent back by the runtime over the
		// event stream after a periodic update poll or a manual check/download completes)
		case 'update.status_changed': {
			updates.applyStatus(event.payload);
			break;
		}
		// Tray intents (script notify.trayShow/… → runtime notify_bridge → events.drain):
		// drive system tray visibility/badge/tooltip. The tray itself belongs to the GUI (tauri TrayIcon);
		// the runtime only emits intents; in tauri v2 the badge works only on Windows/macOS, and is a no-op on Linux.
		case 'tray.show':
		case 'tray.hide':
		case 'tray.badge':
		case 'tray.tooltip': {
			applyTrayEvent(event.method, event.payload?.text, event.timestamp);
			break;
		}
	}
}

/// Apply tray intents to the system tray (tauri tray_control command).
/// Outside Tauri (browser dev mode) there is no `__TAURI_INVOKE__`, so only log the event.
function applyTrayEvent(method: string, text: unknown, timestamp: number) {
	const action = method.replace('tray.', '');
	const invoke = (window as any).__TAURI_INVOKE__;
	if (invoke) {
		invoke('tray_control', {
			action,
			text: typeof text === 'string' ? text : null,
		}).catch((error: unknown) => {
			logs.addRuntime(`托盘控制失败: ${String(error)}`, 'error', timestamp); // i18n-keep
		});
	}
	logs.addRuntime(`托盘: ${action}${typeof text === 'string' ? `（${text}）` : ''}`, 'info', timestamp); // i18n-keep
}

export function createEventPoller() {
	let timer: ReturnType<typeof setInterval> | undefined;
	let running = false;

	async function tick() {
		const invoke = (window as any).__TAURI_INVOKE__;
		if (!invoke) return;
		try {
			const result = (await invoke('drain_events')) as {
				events?: RuntimeEvent[];
				dropped?: number;
			} | undefined;
			if (result && typeof result.dropped === 'number') {
				logs.notifyDropped(result.dropped);
			}
			const events = result?.events;
			if (Array.isArray(events)) {
				for (const event of events) {
					try {
						dispatch(event);
					} catch {
						// A failure dispatching one event must not affect the rest
					}
				}
			}
		} catch {
			// Transient error (e.g. runtime temporarily unavailable); retry on the next tick
		}
	}

	return {
		start() {
			if (running) return;
			running = true;
			tick(); // pull once immediately
			timer = setInterval(tick, POLL_INTERVAL_MS);
		},
		stop() {
			running = false;
			if (timer !== undefined) {
				clearInterval(timer);
				timer = undefined;
			}
		},
	};
}
