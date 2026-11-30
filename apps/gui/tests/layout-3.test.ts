import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';
import { render, screen, fireEvent, waitFor } from '@testing-library/svelte';
import App from '../src/App.svelte';
import TopBar from '$lib/components/layout/TopBar.svelte';
import Page from '../src/routes/macros/+page.svelte';
import { connection } from '$lib/stores/connection';
import { logs } from '$lib/stores/logs';
import { profiles } from '$lib/stores/profiles';
import { macros } from '$lib/stores/macros';
import { installCanvasStub, installPointerCaptureStub, installTolerantStyleAttrStub, uninstallTolerantStyleAttrStub } from './helpers/test-utils';

/**
 * Layout group 3: all TopBar remote link status types, profile dropdown empty-description fallback,
 * macros page recording banner.
 */

beforeEach(async () => {
	delete (window as any).__TAURI_INVOKE__;
	installPointerCaptureStub();
	installTolerantStyleAttrStub();
	installCanvasStub();
	logs.clear();
	for (const p of get(profiles)) await profiles.remove(p.id);
	await connection.connect();
});

afterEach(() => {
	uninstallTolerantStyleAttrStub();
	vi.restoreAllMocks();
});

describe('TopBar: remote link status badge', () => {
	it.each([
		['connected', '远程在线'], // i18n-keep
		['reconnecting', '远程重连'], // i18n-keep
		['connecting', '远程连接中'], // i18n-keep
		['error', '远程异常'], // i18n-keep
		['disconnected', '远程离线'], // i18n-keep
	])('remote state %s shows %s', async (state, text) => {
		connection.setRemoteState(state as any, '');
		render(TopBar);
		expect(screen.getByText(text)).toBeInTheDocument();
	});
});

describe('TopBar: profile dropdown empty-description fallback', () => {
	it('a profile with no description shows its id as the subtitle', async () => {
		await profiles.importFromJson(JSON.stringify({
			id: 'nodesc',
			name: 'no-description-profile',
			description: '',
			version: '1.0',
			window: { title: '', className: '', processName: '', exactMatch: false, fullscreen: false },
			colors: [], images: [], triggers: [], scripts: [],
			hotkeys: { start: ['F5'], stop: ['F6'], pause: ['F7'], emergencyStop: ['F12'] },
			settings: {},
		}));
		const { container } = render(TopBar);
		await fireEvent.click(container.querySelector('.profile-btn')!);
		await waitFor(() => {
			expect(screen.getByText('nodesc')).toBeInTheDocument();
		});
	});
});

describe('Macros page: recording status banner', () => {
	it('the idle banner is not lit in dev mode', async () => {
		render(Page);
		// dev has no invoke: record is a no-op, banner stays idle
		expect(document.querySelector('.recording-banner')!.className).not.toContain('active');
		expect(get(macros).recording).toBe(false);
	});
});

describe('App: shell render', () => {
	it('mounting in dev mode renders the content area', async () => {
		const { container } = render(App);
		await waitFor(() => {
			expect(container.querySelector('.content-area')).toBeTruthy();
		});
		expect(get(logs).some(e => e.message === '开发模式已启动')).toBe(true); // i18n-keep
	});
});
