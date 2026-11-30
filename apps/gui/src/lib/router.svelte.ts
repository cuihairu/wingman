import { writable, derived } from 'svelte/store';

/// Normalize the hash: `#/scripts` and `#scripts` are equivalent (external links/refreshes often use the slashed form);
/// otherwise pageMap finds no matching page and the content area renders blank.
function normalize(raw: string): string {
	return raw.replace(/^\/+/, '').trim() || 'dashboard';
}

function createRouter() {
	const hash = writable(normalize(window.location.hash.slice(1)));

	function navigate(page: string) {
		const route = normalize(page);
		window.location.hash = route;
		hash.set(route);
	}

	function init() {
		window.addEventListener('hashchange', () => {
			hash.set(normalize(window.location.hash.slice(1)));
		});
	}

	const current = derived(hash, ($hash) => $hash);
	const state = derived(hash, ($hash) => ({ current: $hash }));

	return { subscribe: state.subscribe, current, navigate, init };
}

export const router = createRouter();
