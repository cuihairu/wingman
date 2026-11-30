import { writable, get } from 'svelte/store';
import { settings } from './settings';

export type LogLevel = 'debug' | 'info' | 'success' | 'warning' | 'error';

export type LogSource = 'gui' | 'runtime';

export interface LogEntry {
	time: string;
	message: string;
	type: LogLevel;
	/** Log source: local GUI actions / runtime event stream */
	source: LogSource;
}

/// Buffer cap to prevent unbounded growth when runtime logs arrive at high frequency.
const MAX_LOG_ENTRIES = 1000;

/// Level weights (used to filter runtime logs by settings.logLevel)
const LEVEL_WEIGHT: Record<LogLevel, number> = {
	debug: 0,
	info: 1,
	success: 1,
	warning: 2,
	error: 3,
};

const SETTINGS_LEVEL: Record<string, LogLevel> = {
	debug: 'debug',
	info: 'info',
	warn: 'warning',
	error: 'error',
};

function createLogsStore() {
	const store = writable<LogEntry[]>([]);
	/// Cumulative count of events dropped by the runtime's bounded buffer (increments on EventBuffer overflow)
	let droppedCount = 0;
	const dropped = writable(0);

	function getCurrentTime(): string {
		const now = new Date();
		return `[${now.toTimeString().split(' ')[0]}]`;
	}

	function formatTimestamp(ts?: number): string {
		if (!ts) return getCurrentTime();
		const d = new Date(ts);
		if (Number.isNaN(d.getTime())) return getCurrentTime();
		return `[${d.toTimeString().split(' ')[0]}]`;
	}

	function append(entry: LogEntry) {
		store.update(logs => {
			const next = logs.length >= MAX_LOG_ENTRIES
				? logs.slice(logs.length - MAX_LOG_ENTRIES + 1)
				: logs.slice();
			next.push(entry);
			return next;
		});
	}

	/// Whether a runtime log meets the display level configured in the GUI
	function passesLevelFilter(level: LogLevel): boolean {
		const configured = SETTINGS_LEVEL[get(settings).logLevel] ?? 'info';
		return LEVEL_WEIGHT[level] >= LEVEL_WEIGHT[configured];
	}

	return {
		subscribe: store.subscribe,
		dropped: { subscribe: dropped.subscribe },
		add(message: string, type: LogLevel = 'info') {
			append({ time: getCurrentTime(), message, type, source: 'gui' });
		},
		/// Receive log events pushed by the runtime (from events.drain).
		/// Entries below settings.logLevel are dropped at the entry point.
		addRuntime(message: string, type: LogLevel = 'info', ts?: number) {
			if (!passesLevelFilter(type)) return;
			append({ time: formatTimestamp(ts), message, type, source: 'runtime' });
		},
		/// Runtime EventBuffer overflow drop count (cumulative, only ever increases)
		notifyDropped(total: number) {
			if (typeof total === 'number' && total > droppedCount) {
				droppedCount = total;
				dropped.set(total);
			}
		},
		clear() {
			store.set([]);
			droppedCount = 0;
			dropped.set(0);
		},
	};
}

export const logs = createLogsStore();
