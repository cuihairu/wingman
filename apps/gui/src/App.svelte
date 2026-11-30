<script lang="ts">
	import Sidebar from '$lib/components/layout/Sidebar.svelte';
	import TopBar from '$lib/components/layout/TopBar.svelte';
	import { router } from '$lib/router.svelte';
	import { connection } from '$lib/stores/connection';
	import { settings } from '$lib/stores/settings';
	import { scripts } from '$lib/stores/scripts';
	import { triggers } from '$lib/stores/triggers';
	import { profiles, activeProfile } from '$lib/stores/profiles';
	import { logs } from '$lib/stores/logs';
	import { screen } from '$lib/stores/screen';
	import { createEventPoller } from '$lib/stores/events';

	import DashboardPage from './routes/dashboard/+page.svelte';
	import ScriptsPage from './routes/scripts/+page.svelte';
	import ScreenPage from './routes/screen/+page.svelte';
	import LogsPage from './routes/logs/+page.svelte';
	import SettingsPage from './routes/settings/+page.svelte';
	import TriggersPage from './routes/triggers/+page.svelte';
	import MacrosPage from './routes/macros/+page.svelte';
	import UpdatesPage from './routes/updates/+page.svelte';

	// Route → page component dispatch table (router.current is always a valid key)
	const pageMap: Record<string, typeof DashboardPage> = {
		dashboard: DashboardPage,
		scripts: ScriptsPage,
		screen: ScreenPage,
		logs: LogsPage,
		settings: SettingsPage,
		triggers: TriggersPage,
		macros: MacrosPage,
		updates: UpdatesPage,
	};
	const CurrentPage = $derived(pageMap[$router.current]!);

	router.init();

	const invoke = (window as any).__TAURI_INVOKE__;

	// runtime → GUI event polling (logs/triggers/screenshots)
	const eventPoller = createEventPoller();

	async function loadAllData() {
		await Promise.allSettled([
			scripts.load(),
			triggers.load(),
			profiles.load(),
			profiles.loadActive(),
		]);
	}

	async function autoStartProfileScripts() {
		if (!$settings.autoStart || !$activeProfile) return;
		const startupScripts = $activeProfile.scripts.filter(script => script.autoStart);
		for (const script of startupScripts) {
			try {
				await scripts.start(script.name, script.path);
				logs.add(`已自动启动脚本: ${script.name}`, 'success'); // i18n-keep: GUI log text, asserted in app-invoke*.test.ts
			} catch (error: any) {
				logs.add(`自动启动脚本失败 ${script.name}: ${error}`, 'error'); // i18n-keep: GUI log text, asserted in app-invoke-2.test.ts
			}
		}
	}

	// Reload data and restore auto-start scripts after reconnection (shared by initial connect and auto/manual reconnect)
	connection.onReconnected(async () => {
		await loadAllData();
		await autoStartProfileScripts();
	});

	$effect(() => {
		if (!invoke) {
			// Dev mode: load mock data
			void connection.connect();
			scripts.loadDevData();
			triggers.loadDevData();
			profiles.loadDevData();
			screen.loadDevData();
			logs.add('开发模式已启动', 'info'); // i18n-keep: GUI log text, asserted in app-shell.test.ts / layout-3.test.ts
		} else {
			// Production mode: connect automatically; on failure, enter exponential-backoff auto-reconnect
			(async () => {
				try {
					await connection.connect($settings.ipcEndpoint);
					logs.add('已自动连接到本地 runtime IPC', 'success'); // i18n-keep: GUI log text, asserted in app-invoke-2.test.ts
				} catch (error: any) {
					logs.add(`自动连接失败: ${error}`, 'warning'); // i18n-keep: GUI log text, asserted in app-invoke*.test.ts
					connection.scheduleReconnect();
				}
			})();
		}
	});

	// Periodic heartbeat while connected: on failure mark disconnected and trigger auto-reconnect (scheduled inside the store)
	$effect(() => {
		if (!invoke) return;
		const interval = window.setInterval(async () => {
			if (!$connection.connected) return;
			const status = await connection.refresh();
			if (!status) {
				logs.add(`与本地 runtime 的连接中断: ${$connection.ipc.message}`, 'warning'); // i18n-keep: GUI log text, asserted in app-invoke-2.test.ts / pages-misc-5.test.ts
			}
		}, 5000);
		return () => window.clearInterval(interval);
	});

	// Poll runtime events only while connected; stop when disconnected to avoid pointless requests
	$effect(() => {
		if (!invoke) return;
		if ($connection.connected) {
			eventPoller.start();
			return () => eventPoller.stop();
		}
	});
</script>

<div class="app-container">
	<Sidebar />

	<main class="main-content">
		{#if $connection.paused}
			<div class="pause-banner">
				<span>⏸️ 所有功能已暂停</span><!-- i18n-keep -->
				<button class="btn btn-primary" onclick={() => connection.togglePause()}>恢复运行</button><!-- i18n-keep -->
			</div>
		{/if}

		<TopBar />

		<div class="content-area">
			<CurrentPage />
		</div>
	</main>
</div>

<style>
	.app-container {
		display: flex;
		height: 100vh;
	}

	.main-content {
		flex: 1;
		display: flex;
		flex-direction: column;
		min-width: 0;
		overflow: hidden;
	}

	.pause-banner {
		background: var(--accent-yellow);
		color: var(--bg-primary);
		padding: 12px 20px;
		display: flex;
		align-items: center;
		justify-content: space-between;
	}

	.content-area {
		flex: 1;
		min-width: 0;
		overflow-y: auto;
		padding: 24px;
	}

	.btn {
		display: inline-flex;
		align-items: center;
		gap: 6px;
		padding: 8px 16px;
		border: 1px solid var(--border-color);
		border-radius: 6px;
		background: var(--bg-tertiary);
		color: var(--text-primary);
		font-size: 14px;
		cursor: pointer;
		transition: all 0.2s;
	}

	.btn-primary {
		background: var(--accent-green);
		color: white;
		border-color: var(--accent-green);
	}

	.btn-primary:hover {
		background: #2ea043;
	}
</style>
