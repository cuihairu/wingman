<script lang="ts">
	import { connection } from '$lib/stores/connection';
	import { settings } from '$lib/stores/settings';
	import { logs } from '$lib/stores/logs';
	import { profiles, activeProfile, type GameProfile } from '$lib/stores/profiles';

	let editingProfile = $state<GameProfile | null>(null);
	let showCreateDialog = $state(false);
	let newProfileName = $state('');

	const connectBusy = $derived(
		$connection.ipc.state === 'connecting' || $connection.ipc.state === 'reconnecting'
	);

	const connectButtonText = $derived.by(() => {
		switch ($connection.ipc.state) {
			case 'connected': return '断开'; // i18n-keep
			case 'connecting': return '连接中...'; // i18n-keep
			case 'reconnecting': return `重连中 (${$connection.ipc.attempts})`; // i18n-keep
			default: return '连接'; // i18n-keep
		}
	});

	async function handleConnect() {
		try {
			if ($connection.connected) {
				await connection.disconnect();
				logs.add('已断开连接', 'warning'); // i18n-keep
			} else {
				await connection.connect($settings.ipcEndpoint);
				logs.add('已连接到本地 runtime IPC', 'success'); // i18n-keep
			}
		} catch (error: any) {
			logs.add('连接失败: ' + error, 'error'); // i18n-keep
		}
	}

	async function handleRetryNow() {
		try {
			await connection.retryNow();
			logs.add('已重新连接到本地 runtime IPC', 'success'); // i18n-keep
		} catch (error: any) {
			logs.add('重连失败: ' + error, 'error'); // i18n-keep
		}
	}

	function connectStatusText(state: string): string {
		switch (state) {
			case 'connected': return '已连接'; // i18n-keep
			case 'connecting': return '连接中'; // i18n-keep
			case 'reconnecting': return '自动重连中'; // i18n-keep
			case 'error': return '连接错误'; // i18n-keep
			default: return '未连接'; // i18n-keep
		}
	}

	/// runtime view: IPC client online status reported by system.getStatus (refreshed on handshake/heartbeat)
	const runtimeIpcView = $derived.by(() => {
		if (!$connection.connected) return '未知（IPC 未连接）'; // i18n-keep
		const view = $connection.runtimeView.ipcClientConnected;
		return view === null
			? '未知（旧版 runtime）' // i18n-keep
			: view
				? 'IPC 客户端在线' // i18n-keep
				: 'IPC 客户端离线'; // i18n-keep
	});

	/// Remote link: runtime -> Go server connection state (dual source: events + heartbeat)
	const remoteLinkView = $derived.by(() => {
		const remote = $connection.remote;
		if (!remote) return '未知（等待状态同步）'; // i18n-keep
		switch (remote.state) {
			case 'connected': return '已连接'; // i18n-keep
			case 'connecting': return '连接中'; // i18n-keep
			case 'reconnecting': return '重连中'; // i18n-keep
			case 'error': return '连接错误'; // i18n-keep
			default: return '未连接'; // i18n-keep
		}
	});

	function selectProfile(id: string) {
		const p = $profiles.find(p => p.id === id);
		/* istanbul ignore next -- unreachable defensive guard */
		editingProfile = p ? structuredClone(p) : null;
	}

	async function createProfile() {
		if (!newProfileName.trim()) return;
		const id = await profiles.create(newProfileName.trim());
		/* istanbul ignore next -- profiles.create always returns an id */
		if (id) {
			logs.add(`已创建配置: ${newProfileName.trim()}`, 'success'); // i18n-keep
			newProfileName = '';
			showCreateDialog = false;
			selectProfile(id);
		}
	}

	async function saveProfile() {
		/* istanbul ignore next -- unreachable defensive guard */
		if (!editingProfile) return;
		await profiles.update(editingProfile);
		logs.add(`已保存配置: ${editingProfile.name}`, 'success'); // i18n-keep
	}

	async function deleteProfile(id: string) {
		const p = $profiles.find(p => p.id === id);
		/* istanbul ignore next -- unreachable defensive guard */
		if (!p) return;
		const confirmed = confirm(`确定删除配置 "${p.name}" 吗？此操作不可撤销。`); // i18n-keep
		if (!confirmed) return;
		await profiles.remove(id);
		if (editingProfile?.id === id) editingProfile = null;
		logs.add(`已删除配置: ${p.name}`, 'info'); // i18n-keep
	}

	async function exportProfile(id: string) {
		const json = await profiles.exportToJson(id);
		if (json) {
			await navigator.clipboard.writeText(json);
			logs.add('配置已复制到剪贴板', 'success'); // i18n-keep
		}
	}

	async function importProfile() {
		const json = await navigator.clipboard.readText();
		if (!json) return;
		const ok = await profiles.importFromJson(json);
		logs.add(ok ? '导入成功' : '导入失败', ok ? 'success' : 'error'); // i18n-keep
	}

	function resetSettings() {
		settings.update({
			ipcEndpoint: 'wingman',
			orchestratorUrl: 'http://localhost:9527',
			autoReconnect: true,
			autoStart: false,
			minimizeOnStart: false,
			logLevel: 'info',
		});
		logs.add('已恢复默认应用设置', 'info'); // i18n-keep
	}

	// ===== Remote registration config (runtime -> Go server, read/written over local IPC) =====
	let remoteConfig = $state({ serverIp: '', serverPort: 8888, registerToken: '', challengeAuth: false });
	let remoteConfigBusy = $state(false);
	let remoteConfigMessage = $state('');
	let remoteConfigOk = $state(false);
	let showToken = $state(false);

	function setRemoteConfigMessage(message: string, ok: boolean) {
		remoteConfigMessage = message;
		remoteConfigOk = ok;
	}

	async function loadRemoteConfig() {
		const invoke = (window as any).__TAURI_INVOKE__;
		if (!invoke) {
			setRemoteConfigMessage('读取失败: 本地 IPC 未连接', false); // i18n-keep
			return;
		}
		remoteConfigBusy = true;
		try {
			remoteConfig = await invoke('get_remote_config');
			setRemoteConfigMessage('已读取 runtime 当前生效的远程配置', true); // i18n-keep
		} catch (error: any) {
			setRemoteConfigMessage('读取失败: ' + error, false); // i18n-keep
		} finally {
			remoteConfigBusy = false;
		}
	}

	async function saveRemoteConfig() {
		const invoke = (window as any).__TAURI_INVOKE__;
		if (!invoke) {
			setRemoteConfigMessage('保存失败: 本地 IPC 未连接', false); // i18n-keep
			return;
		}
		const serverIp = remoteConfig.serverIp.trim();
		if (!serverIp) {
			setRemoteConfigMessage('Server 地址不能为空', false); // i18n-keep
			return;
		}
		const serverPort = Number(remoteConfig.serverPort);
		if (!Number.isInteger(serverPort) || serverPort < 1 || serverPort > 65535) {
			setRemoteConfigMessage('端口必须为 1-65535 的整数', false); // i18n-keep
			return;
		}
		remoteConfigBusy = true;
		try {
			remoteConfig = await invoke('set_remote_config', {
				serverIp,
				serverPort,
				registerToken: remoteConfig.registerToken,
				challengeAuth: remoteConfig.challengeAuth,
			});
			// runtime hot-rebuilds the remote link and writes the config back to file
			setRemoteConfigMessage('已应用并写回 runtime 配置文件', true); // i18n-keep
			logs.add(`远程注册配置已更新: ${remoteConfig.serverIp}:${remoteConfig.serverPort}`, 'success'); // i18n-keep
		} catch (error: any) {
			setRemoteConfigMessage('保存失败: ' + error, false); // i18n-keep
			logs.add('远程注册配置保存失败: ' + error, 'error'); // i18n-keep
		} finally {
			remoteConfigBusy = false;
		}
	}

	function updateProfileField(field: keyof GameProfile, value: any) {
		/* istanbul ignore next -- unreachable defensive guard */
		if (!editingProfile) return;
		editingProfile = { ...editingProfile, [field]: value };
	}

	function updateWindowField(field: string, value: any) {
		/* istanbul ignore next -- unreachable defensive guard */
		if (!editingProfile) return;
		editingProfile = {
			...editingProfile,
			window: { ...editingProfile.window, [field]: value },
		};
	}

	function updateHotkeyField(field: 'start' | 'stop' | 'pause' | 'emergencyStop', value: string) {
		/* istanbul ignore next -- unreachable defensive guard */
		if (!editingProfile) return;
		editingProfile = {
			...editingProfile,
			hotkeys: {
				...editingProfile.hotkeys,
				[field]: value
					.split(',')
					.map(v => v.trim().toUpperCase())
					.filter(Boolean),
			},
		};
	}
</script>

<div class="page-header">
	<h2 class="page-title">设置</h2><!-- i18n-keep -->
	<p class="page-subtitle">配置连接和应用程序选项</p><!-- i18n-keep -->
</div>

<div class="card">
	<div class="card-header">
		<span class="card-title">连接设置</span><!-- i18n-keep -->
	</div>
	<div class="card-body">
		<div class="form-group">
			<span class="form-label">本地 IPC 端点</span><!-- i18n-keep -->
			<div class="connect-config">
				<input
					type="text"
					id="ipcEndpointInput"
					class="form-input"
					value={$settings.ipcEndpoint}
					onchange={(e) => settings.update({ ipcEndpoint: (e.target as HTMLInputElement).value })}
				>
				<button class="btn btn-primary" onclick={handleConnect} disabled={connectBusy}>
					{connectButtonText}
				</button>
				{#if $connection.ipc.state === 'error' || $connection.ipc.state === 'reconnecting'}
					<button class="btn" onclick={handleRetryNow}>立即重试</button><!-- i18n-keep -->
				{/if}
			</div>
			<div class="ipc-meta">
				<span>当前状态: <strong class:ipc-ok={$connection.connected} class:ipc-bad={!$connection.connected}>{connectStatusText($connection.ipc.state)}</strong></span><!-- i18n-keep -->
				<span>{'实际端点: ' + $connection.ipcEndpoint}</span><!-- i18n-keep -->
				<span>{'runtime 视角: ' + runtimeIpcView}</span><!-- i18n-keep -->
				<span>{'远程链路: ' + remoteLinkView}</span><!-- i18n-keep -->
				{#if $connection.ipc.state === 'reconnecting'}
					<span>{'自动重连第 ' + $connection.ipc.attempts + ' 次（指数退避，最长 30s）'}</span><!-- i18n-keep -->
				{/if}
			</div>
			{#if $connection.ipc.message}
				<div class="ipc-error" title={$connection.ipc.message}>{$connection.ipc.message}</div>
			{/if}
			<div class="empty-hint">断线后将按 1s → 2s → 4s ... 指数退避自动重连（可在下方开关），连接状态指示器可点击立即重试。</div><!-- i18n-keep -->
		</div>
	</div>
</div>

<div class="card">
	<div class="card-header">
		<span class="card-title">Dashboard / Orchestrator</span>
	</div>
	<div class="card-body">
		<div class="form-group">
			<span class="form-label">Orchestrator API 地址</span><!-- i18n-keep -->
			<input
				type="text"
				class="form-input"
				value={$settings.orchestratorUrl}
				onchange={(e) => settings.update({ orchestratorUrl: (e.target as HTMLInputElement).value.trim() || 'http://localhost:9527' })}
				placeholder="http://localhost:9527"
			>
			<div class="empty-hint">Dashboard 默认通过 `/api` 访问服务端；GUI 这里记录本机编排服务地址，供后续一键打开和联调使用。</div><!-- i18n-keep -->
		</div>
	</div>
</div>

<div class="card">
	<div class="card-header">
		<span class="card-title">远程注册配置</span><!-- i18n-keep -->
		<div class="card-actions">
			<button class="btn btn-sm" onclick={loadRemoteConfig} disabled={remoteConfigBusy}>读取当前配置</button><!-- i18n-keep -->
		</div>
	</div>
	<div class="card-body">
		<div class="form-group">
			<span class="form-label">Server 地址</span><!-- i18n-keep -->
			<input
				type="text"
				class="form-input remote-input"
				bind:value={remoteConfig.serverIp}
				placeholder={'例如 10.0.0.8 或 orchestrator.example.com' /* i18n-keep */}
				disabled={remoteConfigBusy}
			>
		</div>
		<div class="form-group">
			<span class="form-label">端口</span><!-- i18n-keep -->
			<input
				type="number"
				class="form-input remote-input"
				bind:value={remoteConfig.serverPort}
				min="1"
				max="65535"
				placeholder="8888"
				disabled={remoteConfigBusy}
			>
		</div>
		<div class="form-group">
			<span class="form-label">注册令牌（A3-P1）</span><!-- i18n-keep -->
			<div class="token-row">
				<input
					type={showToken ? 'text' : 'password'}
					class="form-input"
					bind:value={remoteConfig.registerToken}
					placeholder={'留空表示不携带令牌' /* i18n-keep */}
					disabled={remoteConfigBusy}
				>
				<button class="btn btn-sm" onclick={() => showToken = !showToken}>
					{showToken ? '隐藏' : '显示'}<!-- i18n-keep -->
				</button>
			</div>
		</div>
		<div class="form-group">
			<span class="form-label">Challenge 注册鉴权（A3-P2）</span><!-- i18n-keep -->
			<label class="remote-challenge-row">
				<input
					type="checkbox"
					bind:checked={remoteConfig.challengeAuth}
					disabled={remoteConfigBusy}
				>
				<span>开启后注册走 HMAC 挑战应答，令牌明文不再经过网络（需 Go server 为新版）</span><!-- i18n-keep -->
			</label>
		</div>
		<button class="btn btn-primary" onclick={saveRemoteConfig} disabled={remoteConfigBusy}>
			{remoteConfigBusy ? '应用中...' : '保存并应用'}<!-- i18n-keep -->
		</button>
		{#if remoteConfigMessage}
			<div class="remote-config-msg" class:msg-ok={remoteConfigOk} class:msg-bad={!remoteConfigOk}>
				{remoteConfigMessage}
			</div>
		{/if}
		<div class="empty-hint">
			保存后 runtime 会热重建远程链路（无需重启），并把配置写回 agent.toml；注册令牌仅经本地 IPC 传递，Dashboard / Go server 侧无法改写。<!-- i18n-keep -->
		</div>
	</div>
</div>

<div class="card">
	<div class="card-header">
		<span class="card-title">应用程序</span><!-- i18n-keep -->
		<button class="btn btn-sm" onclick={resetSettings}>恢复默认</button><!-- i18n-keep -->
	</div>
	<div class="card-body">
		<div class="form-group">
			<span class="form-label">启动时最小化到托盘</span><!-- i18n-keep -->
			<label class="checkbox-label">
				<input
					type="checkbox"
					checked={$settings.minimizeOnStart}
					onchange={() => settings.update({ minimizeOnStart: !$settings.minimizeOnStart })}
				>
				<span>启用</span><!-- i18n-keep -->
			</label>
		</div>
		<div class="form-group">
			<span class="form-label">自动重连</span><!-- i18n-keep -->
			<label class="checkbox-label">
				<input
					type="checkbox"
					checked={$settings.autoReconnect}
					onchange={() => settings.update({ autoReconnect: !$settings.autoReconnect })}
				>
				<span>启用</span><!-- i18n-keep -->
			</label>
		</div>
		<div class="form-group">
			<span class="form-label">启动后自动加载当前配置脚本</span><!-- i18n-keep -->
			<label class="checkbox-label">
				<input
					type="checkbox"
					checked={$settings.autoStart}
					onchange={() => settings.update({ autoStart: !$settings.autoStart })}
				>
				<span>启用</span><!-- i18n-keep -->
			</label>
		</div>
		<div class="form-group">
			<span class="form-label">日志级别</span><!-- i18n-keep -->
			<select
				class="form-input"
				value={$settings.logLevel}
				onchange={(e) => settings.update({ logLevel: (e.target as HTMLSelectElement).value as any })}
			>
				<option value="debug">debug</option>
				<option value="info">info</option>
				<option value="warn">warn</option>
				<option value="error">error</option>
			</select>
		</div>
	</div>
</div>

<!-- Profile management -->
<div class="profiles-layout">
	<div class="card">
		<div class="card-header">
			<span class="card-title">游戏配置</span><!-- i18n-keep -->
			<div class="card-actions">
				<button class="btn btn-sm" onclick={importProfile}>导入</button><!-- i18n-keep -->
				<button class="btn btn-sm btn-primary" onclick={() => showCreateDialog = true}>新建配置</button><!-- i18n-keep -->
			</div>
		</div>
		<div class="card-body">
			{#if showCreateDialog}
				<div class="create-dialog">
					<input
						type="text"
						class="form-input"
						placeholder={'配置名称' /* i18n-keep */}
						bind:value={newProfileName}
						onkeydown={(e) => e.key === 'Enter' && createProfile()}
					/>
					<div class="dialog-actions">
						<button class="btn btn-sm" onclick={() => { showCreateDialog = false; newProfileName = ''; }}>取消</button><!-- i18n-keep -->
						<button class="btn btn-sm btn-primary" onclick={createProfile}>创建</button><!-- i18n-keep -->
					</div>
				</div>
			{/if}

			{#if $profiles.length === 0}
				<div class="empty-state">暂无配置，点击"新建配置"创建</div><!-- i18n-keep -->
			{:else}
				<div class="profile-list">
					{#each $profiles as profile}
						<div class="profile-card" class:active={$activeProfile?.id === profile.id}>
							<button class="profile-card-info" onclick={() => selectProfile(profile.id)}>
								<div class="profile-card-name">{profile.name}</div>
								<div class="profile-card-desc">{profile.description || profile.id}</div>
							</button>
							<div class="profile-card-actions">
								{#if $activeProfile?.id !== profile.id}
									<button class="btn-icon-sm" title={'激活' /* i18n-keep */} onclick={() => profiles.setActive(profile.id)}>
										<svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><polygon points="5 3 19 12 5 21 5 3"></polygon></svg>
									</button>
								{:else}
									<span class="active-badge">当前</span><!-- i18n-keep -->
								{/if}
								<button class="btn-icon-sm" title={'导出' /* i18n-keep */} onclick={() => exportProfile(profile.id)}>
									<svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4"></path><polyline points="7 10 12 15 17 10"></polyline><line x1="12" y1="15" x2="12" y2="3"></line></svg>
								</button>
								<button class="btn-icon-sm" title={'删除' /* i18n-keep */} onclick={() => deleteProfile(profile.id)}>
									<svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><polyline points="3 6 5 6 21 6"></polyline><path d="M19 6v14a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V6m3 0V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2"></path></svg>
								</button>
							</div>
						</div>
					{/each}
				</div>
			{/if}
		</div>
	</div>

	<!-- Editor panel -->
	<div class="card">
		<div class="card-header">
			<span class="card-title">{editingProfile ? `编辑: ${editingProfile.name}` : '选择一个配置'}</span><!-- i18n-keep -->
		</div>
		<div class="card-body">
			{#if !editingProfile}
				<div class="empty-state">从左侧选择一个配置进行编辑</div><!-- i18n-keep -->
			{:else}
				<div class="editor-form">
					<div class="form-group">
						<span class="form-label">名称</span><!-- i18n-keep -->
						<input
							type="text"
							class="form-input"
							value={editingProfile.name}
							oninput={(e) => updateProfileField('name', (e.target as HTMLInputElement).value)}
						/>
					</div>
					<div class="form-group">
						<span class="form-label">描述</span><!-- i18n-keep -->
						<input
							type="text"
							class="form-input"
							value={editingProfile.description}
							oninput={(e) => updateProfileField('description', (e.target as HTMLInputElement).value)}
						/>
					</div>

					<div class="form-section">
						<h4>窗口绑定</h4><!-- i18n-keep -->
						<div class="form-group">
							<span class="form-label">窗口标题</span><!-- i18n-keep -->
							<input
								type="text"
								class="form-input"
								value={editingProfile.window.title}
								oninput={(e) => updateWindowField('title', (e.target as HTMLInputElement).value)}
								placeholder={'窗口标题（模糊匹配）' /* i18n-keep */}
							/>
						</div>
						<div class="form-group">
							<span class="form-label">进程名</span><!-- i18n-keep -->
							<input
								type="text"
								class="form-input"
								value={editingProfile.window.processName}
								oninput={(e) => updateWindowField('processName', (e.target as HTMLInputElement).value)}
								placeholder="game.exe"
							/>
						</div>
						<div class="form-row">
							<label class="checkbox-label">
								<input
									type="checkbox"
									checked={editingProfile.window.exactMatch}
									onchange={() => updateWindowField('exactMatch', !editingProfile!.window.exactMatch)}
								/>
								<span>精确匹配</span><!-- i18n-keep -->
							</label>
							<label class="checkbox-label">
								<input
									type="checkbox"
									checked={editingProfile.window.fullscreen}
									onchange={() => updateWindowField('fullscreen', !editingProfile!.window.fullscreen)}
								/>
								<span>全屏模式</span><!-- i18n-keep -->
							</label>
						</div>
					</div>

					<div class="form-section">
						<h4>{'颜色配置 (' + editingProfile.colors.length + ')'}</h4><!-- i18n-keep -->
						{#if editingProfile.colors.length === 0}
							<div class="empty-hint">暂无颜色配置</div><!-- i18n-keep -->
						{:else}
							{#each editingProfile.colors as color, i}
								<div class="inline-item">
									<span class="color-dot" style={'background: rgb(' + color.r + ',' + color.g + ',' + color.b + ')'}></span>
									<span>{color.name}</span>
									<span class="item-detail">{'容差 ' + color.tolerance}</span><!-- i18n-keep -->
								</div>
							{/each}
						{/if}
					</div>

					<div class="form-section">
						<h4>{'图像配置 (' + editingProfile.images.length + ')'}</h4><!-- i18n-keep -->
						{#if editingProfile.images.length === 0}
							<div class="empty-hint">暂无图像配置</div><!-- i18n-keep -->
						{:else}
							{#each editingProfile.images as image}
								<div class="inline-item">
									<span>{image.name}</span>
									<span class="item-detail">{image.path}</span>
								</div>
							{/each}
						{/if}
					</div>

					<div class="form-section">
						<h4>{'触发器 (' + editingProfile.triggers.length + ')'}</h4><!-- i18n-keep -->
						{#if editingProfile.triggers.length === 0}
							<div class="empty-hint">暂无触发器</div><!-- i18n-keep -->
						{:else}
							{#each editingProfile.triggers as trigger}
								<div class="inline-item">
									<span>{trigger.name}</span>
									<span class="item-detail">{trigger.type + ' · ' + (trigger.enabled ? '启用' : '禁用')}</span><!-- i18n-keep -->
								</div>
							{/each}
						{/if}
					</div>

					<div class="form-section">
						<h4>{'脚本 (' + editingProfile.scripts.length + ')'}</h4><!-- i18n-keep -->
						{#if editingProfile.scripts.length === 0}
							<div class="empty-hint">暂无脚本</div><!-- i18n-keep -->
						{:else}
							{#each editingProfile.scripts as script}
								<div class="inline-item">
									<span>{script.name}</span>
									<span class="item-detail">{script.path}</span>
								</div>
							{/each}
						{/if}
					</div>

					<div class="form-section">
						<h4>热键</h4><!-- i18n-keep -->
						<div class="form-group">
							<span class="form-label">启动</span><!-- i18n-keep -->
							<input
								type="text"
								class="form-input"
								value={editingProfile.hotkeys.start.join(', ')}
								oninput={(e) => updateHotkeyField('start', (e.target as HTMLInputElement).value)}
								placeholder="F5"
							/>
						</div>
						<div class="form-group">
							<span class="form-label">停止</span><!-- i18n-keep -->
							<input
								type="text"
								class="form-input"
								value={editingProfile.hotkeys.stop.join(', ')}
								oninput={(e) => updateHotkeyField('stop', (e.target as HTMLInputElement).value)}
								placeholder="F6"
							/>
						</div>
						<div class="form-group">
							<span class="form-label">暂停/恢复</span><!-- i18n-keep -->
							<input
								type="text"
								class="form-input"
								value={editingProfile.hotkeys.pause.join(', ')}
								oninput={(e) => updateHotkeyField('pause', (e.target as HTMLInputElement).value)}
								placeholder="F7"
							/>
						</div>
						<div class="form-group">
							<span class="form-label">急停</span><!-- i18n-keep -->
							<input
								type="text"
								class="form-input"
								value={editingProfile.hotkeys.emergencyStop.join(', ')}
								oninput={(e) => updateHotkeyField('emergencyStop', (e.target as HTMLInputElement).value)}
								placeholder="F12"
							/>
						</div>
						<div class="empty-hint">使用逗号分隔多个快捷键，例如 `CTRL+SHIFT+P, F7`。</div><!-- i18n-keep -->
						<div class="empty-hint">当前语义：启动=启动当前配置脚本，停止=停止当前配置脚本，暂停=暂停/恢复全部已加载脚本，急停=立即停止全部已加载脚本。</div><!-- i18n-keep -->
					</div>

					<div class="form-actions">
						<button class="btn btn-primary" onclick={saveProfile}>保存</button><!-- i18n-keep -->
						<button class="btn" onclick={() => profiles.setActive(editingProfile!.id)}>设为当前</button><!-- i18n-keep -->
					</div>
				</div>
			{/if}
		</div>
	</div>
</div>

<style>
	.page-header { margin-bottom: 24px; }
	.page-title { font-size: 24px; font-weight: 600; color: var(--text-primary); margin-bottom: 8px; }
	.page-subtitle { font-size: 14px; color: var(--text-secondary); }

	.card {
		background: var(--bg-secondary);
		border: 1px solid var(--border-color);
		border-radius: 8px;
		margin-bottom: 16px;
	}

	.card-header {
		padding: 16px;
		border-bottom: 1px solid var(--border-color);
		display: flex;
		align-items: center;
		justify-content: space-between;
	}

	.card-title { font-size: 15px; font-weight: 500; color: var(--text-primary); }
	.card-body { padding: 16px; }
	.card-actions { display: flex; gap: 8px; }

	.form-group { margin-bottom: 20px; }
	.form-label { display: block; font-size: 13px; color: var(--text-secondary); margin-bottom: 8px; }

	.form-input {
		width: 100%;
		padding: 10px 12px;
		background: var(--bg-primary);
		border: 1px solid var(--border-color);
		border-radius: 6px;
		color: var(--text-primary);
		font-size: 14px;
	}

	.form-input:focus { outline: none; border-color: var(--accent-blue); }

	.connect-config { display: flex; gap: 12px; align-items: flex-end; flex-wrap: wrap; }

	.ipc-meta {
		display: flex;
		flex-wrap: wrap;
		gap: 4px 16px;
		margin-top: 10px;
		font-size: 12px;
		color: var(--text-secondary);
	}

	.ipc-ok { color: var(--accent-green); font-weight: 500; }
	.ipc-bad { color: var(--accent-red); font-weight: 500; }

	.ipc-error {
		margin-top: 8px;
		padding: 8px 12px;
		border: 1px solid rgba(248, 81, 73, 0.42);
		border-radius: 6px;
		background: rgba(248, 81, 73, 0.08);
		color: var(--accent-red);
		font-size: 12px;
		overflow: hidden;
		text-overflow: ellipsis;
		white-space: nowrap;
	}

	.remote-input { max-width: 360px; display: block; }
	.token-row { display: flex; gap: 8px; align-items: center; max-width: 440px; }
	.token-row .form-input { flex: 1; }
	.remote-challenge-row {
		display: flex;
		gap: 8px;
		align-items: center;
		max-width: 440px;
		font-size: 12px;
		color: var(--text-secondary);
		cursor: pointer;
	}
	.remote-config-msg {
		margin-top: 10px;
		padding: 8px 12px;
		border-radius: 6px;
		font-size: 12px;
	}
	.msg-ok {
		border: 1px solid rgba(63, 185, 80, 0.42);
		background: rgba(63, 185, 80, 0.08);
		color: var(--accent-green);
	}
	.msg-bad {
		border: 1px solid rgba(248, 81, 73, 0.42);
		background: rgba(248, 81, 73, 0.08);
		color: var(--accent-red);
	}

	.checkbox-label {
		display: flex;
		align-items: center;
		gap: 8px;
		cursor: pointer;
		font-size: 14px;
	}

	.form-row { display: flex; gap: 20px; margin-bottom: 12px; }
	.form-section { border-top: 1px solid var(--border-color); padding-top: 16px; margin-bottom: 16px; }
	.form-section h4 { font-size: 13px; font-weight: 600; color: var(--text-primary); margin-bottom: 12px; }

	.btn {
		display: inline-flex;
		align-items: center;
		gap: 6px;
		padding: 10px 16px;
		border: 1px solid var(--border-color);
		border-radius: 6px;
		background: var(--bg-tertiary);
		color: var(--text-primary);
		font-size: 14px;
		cursor: pointer;
		transition: all 0.2s;
	}

	.btn:hover { background: var(--border-color); }

	.btn-primary {
		background: var(--accent-green);
		color: white;
		border-color: var(--accent-green);
	}

	.btn-primary:hover { background: #2ea043; }
	.btn-sm { padding: 6px 12px; font-size: 12px; }

	.profiles-layout {
		display: grid;
		grid-template-columns: 320px 1fr;
		gap: 16px;
	}

	.create-dialog {
		padding: 12px;
		background: var(--bg-tertiary);
		border-radius: 6px;
		margin-bottom: 12px;
	}
	.dialog-actions { display: flex; gap: 8px; margin-top: 8px; justify-content: flex-end; }

	.profile-list { display: flex; flex-direction: column; gap: 4px; }
	.profile-card {
		display: flex;
		align-items: center;
		justify-content: space-between;
		padding: 10px 12px;
		border-radius: 6px;
		border: 1px solid transparent;
		transition: all 0.15s;
	}
	.profile-card:hover { background: var(--bg-tertiary); }
	.profile-card.active { background: var(--bg-tertiary); border-color: var(--accent-blue); }
	.profile-card-info {
		cursor: pointer; flex: 1; min-width: 0;
		background: transparent; border: none; padding: 0; text-align: left;
	}
	.profile-card-name { font-size: 13px; font-weight: 500; color: var(--text-primary); }
	.profile-card-desc { font-size: 11px; color: var(--text-secondary); margin-top: 2px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }

	.profile-card-actions { display: flex; gap: 4px; align-items: center; }
	.btn-icon-sm {
		padding: 4px; background: transparent; border: none;
		color: var(--text-secondary); cursor: pointer; border-radius: 4px;
		display: flex; align-items: center;
	}
	.btn-icon-sm:hover { background: var(--border-color); color: var(--text-primary); }
	.active-badge { font-size: 11px; color: var(--accent-green); font-weight: 500; padding: 0 4px; }

	.editor-form { display: flex; flex-direction: column; gap: 16px; }
	.form-actions { display: flex; gap: 8px; padding-top: 16px; border-top: 1px solid var(--border-color); }

	.empty-state { text-align: center; padding: 40px 20px; color: var(--text-secondary); font-size: 13px; }
	.empty-hint { font-size: 12px; color: var(--text-secondary); padding: 8px 0; }

	.inline-item {
		display: flex; align-items: center; gap: 8px;
		padding: 6px 0; font-size: 13px; color: var(--text-primary);
	}
	.item-detail { font-size: 11px; color: var(--text-secondary); margin-left: auto; }
	.color-dot { width: 12px; height: 12px; border-radius: 2px; border: 1px solid var(--border-color); flex-shrink: 0; }
</style>
