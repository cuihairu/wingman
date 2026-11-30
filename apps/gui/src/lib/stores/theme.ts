import { writable } from 'svelte/store';

/// Theme store: 'dark' (default) | 'light'.
/// Switches CSS variable sets via document.documentElement.dataset.theme (see app.css),
/// persists the preference to localStorage, and applies it synchronously at initialization.

export type Theme = 'dark' | 'light';

const STORAGE_KEY = 'wingman.theme';

function isTheme(v: unknown): v is Theme {
	return v === 'dark' || v === 'light';
}

function readStored(): Theme {
	try {
		const v = localStorage.getItem(STORAGE_KEY);
		if (isTheme(v)) return v;
	} catch { /* ignore when localStorage is unavailable (e.g. restricted Tauri webview) */ }
	return 'dark';
}

function applyTheme(theme: Theme) {
	if (typeof document !== 'undefined') {
		document.documentElement.dataset.theme = theme;
	}
}

const initial = readStored();
applyTheme(initial);

export const theme = writable<Theme>(initial);

export function setTheme(theme: Theme) {
	applyTheme(theme);
	try {
		localStorage.setItem(STORAGE_KEY, theme);
	} catch { /* ignore persistence failure */ }
}

export function toggleTheme() {
	const next: Theme = (readStored() === 'dark') ? 'light' : 'dark';
	theme.set(next);
	setTheme(next);
}
