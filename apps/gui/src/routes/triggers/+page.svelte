<script module lang="ts">
	import type { TriggerConfig } from '$lib/stores/triggers';

	/// Placeholder hints for the action value field (click/delay render dedicated fields; unknown types fall back)
	const ACTION_VALUE_PLACEHOLDERS: Record<string, string> = {
		run_script: 'scripts/farm.lua',
		stop_script: '脚本名或路径', // i18n-keep
		pause_script: '脚本名或路径', // i18n-keep
		key_press: 'F1 / 1 / ctrl+s',
		type: '要输入的文本', // i18n-keep
		show_message: '消息内容', // i18n-keep
		play_audio: 'audio/alert.wav',
		log: '日志内容', // i18n-keep
	};

	export function actionValuePlaceholder(type: string): string {
		return ACTION_VALUE_PLACEHOLDERS[type] || '参数'; // i18n-keep
	}
</script>

<script lang="ts">
	import {
		triggers,
		type TriggerConfig,
		type TriggerConditionType,
		type TriggerAction,
	} from '$lib/stores/triggers';
	import { logs } from '$lib/stores/logs';
	import RegionPicker from '$lib/components/RegionPicker.svelte';
	import ColorPicker from '$lib/components/ColorPicker.svelte';
	import ScreenPickerModal from '$lib/components/ScreenPickerModal.svelte';

	let selectedId = $state<string | null>(null);
	let editing = $state<TriggerConfig | null>(null);

	/// Modal sources for click-coordinate / pixel-coordinate picking (region picking is managed inside RegionPicker)
	let clickPickIndex = $state<number | null>(null);
	let pixelPickOpen = $state(false);

	/// Condition types grouped by semantics (rendered as optgroups)
	const conditionGroups = [
		{
			label: '视觉检测', // i18n-keep
			items: [
				{ value: 'color_found', label: '颜色找到' }, // i18n-keep
				{ value: 'color_lost', label: '颜色消失' }, // i18n-keep
				{ value: 'image_found', label: '图像匹配' }, // i18n-keep
				{ value: 'image_lost', label: '图像消失' }, // i18n-keep
				{ value: 'pixel_changed', label: '像素变化' }, // i18n-keep
			],
		},
		{
			label: '窗口 / 进程', // i18n-keep
			items: [
				{ value: 'window_opened', label: '窗口打开' }, // i18n-keep
				{ value: 'window_closed', label: '窗口关闭' }, // i18n-keep
				{ value: 'process_started', label: '进程启动' }, // i18n-keep
				{ value: 'process_stopped', label: '进程退出' }, // i18n-keep
			],
		},
		{
			label: '时间 / 输入', // i18n-keep
			items: [
				{ value: 'time_elapsed', label: '定时触发' }, // i18n-keep
				{ value: 'hotkey_pressed', label: '热键按下' }, // i18n-keep
			],
		},
	];

	const conditionLabels: Record<string, string> = Object.fromEntries(
		conditionGroups.flatMap(g => g.items.map(i => [i.value, i.label]))
	);

	const actionTypes = [
		{ value: 'run_script', label: '运行脚本' }, // i18n-keep
		{ value: 'stop_script', label: '停止脚本' }, // i18n-keep
		{ value: 'pause_script', label: '暂停脚本' }, // i18n-keep
		{ value: 'click', label: '鼠标点击' }, // i18n-keep
		{ value: 'key_press', label: '按键' }, // i18n-keep
		{ value: 'type', label: '输入文本' }, // i18n-keep
		{ value: 'delay', label: '延时' }, // i18n-keep
		{ value: 'show_message', label: '显示消息' }, // i18n-keep
		{ value: 'play_audio', label: '播放音频' }, // i18n-keep
		{ value: 'log', label: '日志' }, // i18n-keep
	];

	const actionLabels: Record<string, string> = Object.fromEntries(
		actionTypes.map(a => [a.value, a.label])
	);

	/// normalizeConditionType always returns a valid type and labels cover the full set; the fallback is defensive
	function conditionLabel(type: string): string {
		/* istanbul ignore next */
		return conditionLabels[type] || type;
	}

	/// normalizeActionType always returns a valid type and labels cover the full set; the fallback is defensive
	function actionLabel(type: string): string {
		/* istanbul ignore next */
		return actionLabels[type] || '参数'; // i18n-keep
	}

	/// Value semantics per condition type
	function conditionValueLabel(type: TriggerConditionType): string | null {
		switch (type) {
			// Color types (color_found/color_lost) are handled by ColorPicker and fall through to default, returning null
			case 'image_found':
			case 'image_lost':
				return '模板图片路径'; // i18n-keep
			case 'pixel_changed':
				return '监测像素坐标 (x,y)'; // i18n-keep
			case 'window_opened':
			case 'window_closed':
				return '窗口标题（模糊匹配）'; // i18n-keep
			case 'process_started':
			case 'process_stopped':
				return '进程名 (如 game.exe)'; // i18n-keep
			case 'hotkey_pressed':
				return '热键（单键，如 F9 / 1 / A）'; // i18n-keep
			default:
				return null;
		}
	}

	/// Whether the condition needs a search region
	function conditionUsesRegion(type: TriggerConditionType): boolean {
		return type === 'color_found' || type === 'color_lost'
			|| type === 'image_found' || type === 'image_lost';
	}

	/// Whether the condition needs a tolerance
	function conditionUsesTolerance(type: TriggerConditionType): boolean {
		return conditionUsesRegion(type) || type === 'pixel_changed';
	}

	function withEditorDefaults(config: TriggerConfig): TriggerConfig {
		const cond = { ...config.condition };
		// normalizeTrigger fills in all fields on every entry point (set/load/add/update); these are editor double-safety guards
		/* istanbul ignore next */
		if (cond.tolerance == null) cond.tolerance = 10;
		/* istanbul ignore next */
		if (cond.interval == null) cond.interval = 1000;
		/* istanbul ignore next */
		if (cond.region == null) cond.region = { x: 0, y: 0, width: 0, height: 0 };
		return {
			...config,
			condition: cond,
			oneShot: config.oneShot ?? false,
			cooldown: config.cooldown ?? 0,
		};
	}

	function selectTrigger(id: string) {
		selectedId = id;
		const t = $triggers.find(t => t.id === id);
		editing = t ? withEditorDefaults(structuredClone(t)) : null;
	}

	async function newTrigger() {
		const fallbackId = Date.now().toString();
		const config: TriggerConfig = withEditorDefaults({
			id: fallbackId,
			name: '新建触发器', // i18n-keep
			enabled: true,
			condition: { type: 'color_found', value: '#ff0000', region: { x: 0, y: 0, width: 0, height: 0 }, tolerance: 10, interval: 1000 },
			actions: [],
		});
		const id = await triggers.add(config) || fallbackId;
		selectTrigger(id);
		logs.add('已创建触发器', 'info'); // i18n-keep
	}

	async function saveTrigger() {
		/* istanbul ignore next -- button already unmounted when the editor panel is absent; defensive guard */
		if (!editing) return;
		await triggers.update(editing.id, editing);
		logs.add(`已保存触发器: ${editing.name}`, 'success'); // i18n-keep
	}

	async function deleteTrigger() {
		/* istanbul ignore next -- action buttons already unmounted when the editor panel is absent */
		if (!editing) return;
		const confirmed = confirm(`确定删除触发器 "${editing.name}" 吗？此操作不可撤销。`); // i18n-keep
		if (!confirmed) return;
		await triggers.remove(editing.id);
		selectedId = null;
		editing = null;
		logs.add('已删除触发器', 'info'); // i18n-keep
	}

	function addAction() {
		/* istanbul ignore next -- action buttons already unmounted when the editor panel is absent */
		if (!editing) return;
		editing = {
			...editing,
			actions: [...editing.actions, { type: 'log', value: '' }],
		};
	}

	function removeAction(index: number) {
		/* istanbul ignore next -- action buttons already unmounted when the editor panel is absent */
		if (!editing) return;
		editing = {
			...editing,
			actions: editing.actions.filter((_, i) => i !== index),
		};
	}

	function moveAction(index: number, delta: number) {
		/* istanbul ignore next -- action buttons already unmounted when the editor panel is absent */
		if (!editing) return;
		const target = index + delta;
		if (target < 0 || target >= editing.actions.length) return;
		const actions = [...editing.actions];
		[actions[index], actions[target]] = [actions[target], actions[index]];
		editing = { ...editing, actions };
	}

	function updateAction(index: number, field: string, value: any) {
		/* istanbul ignore next -- action buttons already unmounted when the editor panel is absent */
		if (!editing) return;
		const actions = [...editing.actions];
		actions[index] = { ...actions[index], [field]: value };
		editing = { ...editing, actions };
	}

	/// Reset unrelated fields when switching action type, keep the reusable ones
	function changeActionType(index: number, type: TriggerAction['type']) {
		/* istanbul ignore next -- action buttons already unmounted when the editor panel is absent */
		if (!editing) return;
		const actions = [...editing.actions];
		const prev = actions[index];
		actions[index] = {
			type,
			value: prev?.type === 'click' || type === 'click' ? prev?.value : prev?.value ?? '',
			x: type === 'click' ? (prev?.x ?? 0) : undefined,
			y: type === 'click' ? (prev?.y ?? 0) : undefined,
			delay: type === 'delay' ? (prev?.delay ?? 500) : undefined,
		};
		editing = { ...editing, actions };
	}

	function parseInt0(v: string): number {
		return parseInt(v) || 0;
	}

	async function toggleTrigger(id: string) {
		await triggers.toggle(id);
	}

	function handleTriggerKeydown(event: KeyboardEvent, id: string) {
		if (event.key === 'Enter' || event.key === ' ') {
			event.preventDefault();
			selectTrigger(id);
		}
	}

	function formatFiredTime(ts?: number): string {
		/* istanbul ignore next -- the template title ternary already filters falsy values (NaN included); guard is defensive */
		if (!ts) return '';
		const d = new Date(ts);
		if (Number.isNaN(d.getTime())) return '';
		return d.toTimeString().split(' ')[0];
	}

	// ---- Pick callbacks ----

	function handleClickPick(result: { position?: { x: number; y: number } }) {
		/* istanbul ignore next -- the pick modal only opens while editing and color-mode confirm always carries a position; the else side is unreachable */
		if (editing && clickPickIndex !== null && result.position) {
			updateAction(clickPickIndex, 'x', result.position.x);
			updateAction(clickPickIndex, 'y', result.position.y);
		}
		clickPickIndex = null;
	}

	function handlePixelPick(result: { position?: { x: number; y: number } }) {
		/* istanbul ignore next -- the pixel-pick modal only opens while editing and confirm always carries a position; the else side is unreachable */
		if (editing && result.position) {
			editing = {
				...editing,
				condition: {
					...editing.condition,
					value: `${result.position.x},${result.position.y}`,
				},
			};
		}
		pixelPickOpen = false;
	}
</script>

<div class="page-header">
	<h2 class="page-title">触发器</h2><!-- i18n-keep -->
	<p class="page-subtitle">管理和配置自动化触发器</p><!-- i18n-keep -->
</div>

<div class="triggers-layout">
	<!-- Left: trigger list -->
	<div class="triggers-list card">
		<div class="card-header">
			<span class="card-title">触发器列表</span><!-- i18n-keep -->
			<button class="btn btn-primary" onclick={newTrigger}>添加触发器</button><!-- i18n-keep -->
		</div>
		<div class="card-body">
			{#if $triggers.length === 0}
				<div class="empty-state">
					<div class="empty-state-icon">⚡</div>
					<div>暂无触发器，点击"添加触发器"创建</div><!-- i18n-keep -->
				</div>
			{:else}
				<div class="trigger-items">
					{#each $triggers as trigger (trigger.id)}
						<div
							class="trigger-item"
							class:active={selectedId === trigger.id}
							role="button"
							tabindex="0"
							onclick={() => selectTrigger(trigger.id)}
							onkeydown={(event) => handleTriggerKeydown(event, trigger.id)}
						>
							<div class="trigger-info">
								<div class="trigger-name-row">
									<span
										class="fired-dot"
										class:lit={!!trigger.last_triggered}
										title={trigger.last_triggered_at
											? `最近命中 ${formatFiredTime(trigger.last_triggered_at)}` /* i18n-keep */
											: '尚未命中' /* i18n-keep */}
									></span>
									<div class="trigger-name">{trigger.name}</div>
								</div>
								<div class="trigger-type">{conditionLabel(trigger.condition.type)}</div>
							</div>
							<button
								class="toggle-btn"
								class:enabled={trigger.enabled}
								onclick={(event) => { event.stopPropagation(); toggleTrigger(trigger.id); }}
								title={trigger.enabled ? '点击禁用' : '点击启用' /* i18n-keep */}
							>
								{trigger.enabled ? '开' : '关'}<!-- i18n-keep -->
							</button>
						</div>
					{/each}
				</div>
			{/if}
		</div>
	</div>

	<!-- Right: editor panel -->
	<div class="editor-panel card">
		<div class="card-header">
			<span class="card-title">{editing ? `编辑触发器${editing.name ? `: ${editing.name}` : ''}` : '选择一个触发器'}</span><!-- i18n-keep -->
		</div>
		<div class="card-body">
			{#if !editing}
				<div class="empty-state">
					<div class="empty-state-icon">📝</div>
					<div>从左侧选择一个触发器进行编辑</div><!-- i18n-keep -->
				</div>
			{:else}
				<div class="editor-form">
					<!-- Basic info -->
					<div class="form-group">
						<label for="triggerNameInput">名称</label><!-- i18n-keep -->
						<input id="triggerNameInput" type="text" bind:value={editing.name} placeholder="触发器名称" /><!-- i18n-keep -->
					</div>

					<!-- Condition config -->
					<div class="form-section">
						<h4>触发条件</h4><!-- i18n-keep -->
						<div class="form-group">
							<label for="triggerConditionTypeSelect">条件类型</label><!-- i18n-keep -->
							<select id="triggerConditionTypeSelect" bind:value={editing.condition.type}>
								{#each conditionGroups as group}
									<optgroup label={group.label}>
										{#each group.items as ct}
											<option value={ct.value}>{ct.label}</option>
										{/each}
									</optgroup>
								{/each}
							</select>
						</div>

						{#if editing.condition.type === 'color_found' || editing.condition.type === 'color_lost'}
							<div class="form-group">
								<span class="field-label">目标颜色（可从屏幕取色）</span><!-- i18n-keep -->
								<ColorPicker bind:value={editing.condition.value} bind:tolerance={editing.condition.tolerance} />
							</div>
						{:else if conditionValueLabel(editing.condition.type)}
							<div class="form-group">
								<span class="field-label">{conditionValueLabel(editing.condition.type)}</span>
								<div class="value-with-pick">
									<input
										type="text"
										bind:value={editing.condition.value}
										placeholder={editing.condition.type === 'pixel_changed' ? '100,200' : ''}
									/>
									{#if editing.condition.type === 'pixel_changed'}
										<button class="pick-btn" title={'从屏幕拾取像素坐标' /* i18n-keep */} onclick={() => pixelPickOpen = true}>
											<svg width="13" height="13" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">
												<path d="M1 12s4-8 11-8 11 8 11 8-4 8-11 8-11-8-11-8z"></path>
												<circle cx="12" cy="12" r="3"></circle>
											</svg>
											拾取<!-- i18n-keep -->
										</button>
									{/if}
								</div>
							</div>
						{/if}

						{#if conditionUsesRegion(editing.condition.type)}
							<div class="form-group">
								<span class="field-label">搜索区域（可在截图上框选）</span><!-- i18n-keep -->
								<RegionPicker bind:value={editing.condition.region} />
								{#if editing.condition.region.width === 0 && editing.condition.region.height === 0}
									<span class="field-hint">区域为 0 时搜索整个屏幕</span><!-- i18n-keep -->
								{/if}
							</div>
						{/if}

						{#if conditionUsesTolerance(editing.condition.type)}
							<div class="form-group">
								<span class="field-label">容差</span><!-- i18n-keep -->
								<input type="number" min="0" max="255" bind:value={editing.condition.tolerance} />
							</div>
						{/if}

						<div class="form-group">
							<label for="triggerCheckIntervalInput">检查间隔 (ms)</label><!-- i18n-keep -->
							<input id="triggerCheckIntervalInput" type="number" min="50" bind:value={editing.condition.interval} placeholder="1000" />
						</div>
					</div>

					<!-- Action list -->
					<div class="form-section">
						<h4>触发动作（按顺序执行）</h4><!-- i18n-keep -->
						{#if editing.actions.length === 0}
							<div class="field-hint">尚无动作，点击下方按钮添加</div><!-- i18n-keep -->
						{/if}
						{#each editing.actions as action, i}
							<div class="action-card">
								<div class="action-head">
									<span class="action-index">{i + 1}</span>
									<select value={action.type} onchange={(e) => changeActionType(i, (e.target as HTMLSelectElement).value as TriggerAction['type'])}>
										{#each actionTypes as at}
											<option value={at.value}>{at.label}</option>
										{/each}
									</select>
									<div class="action-ops">
										<button class="op-btn" onclick={() => moveAction(i, -1)} disabled={i === 0} title={'上移' /* i18n-keep */}>↑</button>
										<button class="op-btn" onclick={() => moveAction(i, 1)} disabled={i === editing.actions.length - 1} title={'下移' /* i18n-keep */}>↓</button>
										<button class="op-btn danger" onclick={() => removeAction(i)} title={'删除动作' /* i18n-keep */}>✕</button>
									</div>
								</div>
								<div class="action-body">
									{#if action.type === 'click'}
										<div class="action-fields">
											<label>
												<span>X</span>
												<input type="number" value={action.x || 0} oninput={(e) => updateAction(i, 'x', parseInt0((e.target as HTMLInputElement).value))} />
											</label>
											<label>
												<span>Y</span>
												<input type="number" value={action.y || 0} oninput={(e) => updateAction(i, 'y', parseInt0((e.target as HTMLInputElement).value))} />
											</label>
											<button class="pick-btn" title={'从屏幕拾取点击坐标' /* i18n-keep */} onclick={() => clickPickIndex = i}>
												<svg width="13" height="13" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">
													<path d="M1 12s4-8 11-8 11 8 11 8-4 8-11 8-11-8-11-8z"></path>
													<circle cx="12" cy="12" r="3"></circle>
												</svg>
												拾取坐标<!-- i18n-keep -->
											</button>
										</div>
									{:else if action.type === 'delay'}
										<div class="action-fields">
											<label>
												<span>延时 (ms)</span><!-- i18n-keep -->
												<input type="number" min="0" step="50" value={action.delay || 0} oninput={(e) => updateAction(i, 'delay', parseInt0((e.target as HTMLInputElement).value))} />
											</label>
										</div>
									{:else}
										<div class="action-fields">
											<label class="grow">
												<span>{actionLabel(action.type)}</span>
												<input
													type="text"
													value={action.value || ''}
													oninput={(e) => updateAction(i, 'value', (e.target as HTMLInputElement).value)}
													placeholder={actionValuePlaceholder(action.type)}
												/>
											</label>
										</div>
									{/if}
								</div>
							</div>
						{/each}
						<button class="btn btn-sm" onclick={addAction}>+ 添加动作</button><!-- i18n-keep -->
					</div>

					<!-- Advanced options -->
					<div class="form-section">
						<h4>高级选项</h4><!-- i18n-keep -->
						<label class="checkbox-label">
							<input type="checkbox" bind:checked={editing.oneShot} />
							<span>仅触发一次</span><!-- i18n-keep -->
						</label>
						<div class="form-group">
							<label for="triggerCooldownInput">冷却时间 (ms)</label><!-- i18n-keep -->
							<input id="triggerCooldownInput" type="number" min="0" bind:value={editing.cooldown} placeholder="0" />
						</div>
					</div>

					<!-- Action buttons -->
					<div class="form-actions">
						<button class="btn btn-primary" onclick={saveTrigger}>保存</button><!-- i18n-keep -->
						<button class="btn btn-danger" onclick={deleteTrigger}>删除</button><!-- i18n-keep -->
					</div>
				</div>
			{/if}
		</div>
	</div>
</div>

{#if clickPickIndex !== null}
	<ScreenPickerModal mode="color" onconfirm={handleClickPick} onclose={() => clickPickIndex = null} />
{/if}

{#if pixelPickOpen}
	<ScreenPickerModal mode="color" onconfirm={handlePixelPick} onclose={() => pixelPickOpen = false} />
{/if}

<style>
	.page-header { margin-bottom: 24px; }
	.page-title { font-size: 24px; font-weight: 600; color: var(--text-primary); margin-bottom: 8px; }
	.page-subtitle { font-size: 14px; color: var(--text-secondary); }

	.triggers-layout {
		display: grid;
		grid-template-columns: 280px 1fr;
		gap: 16px;
		min-height: calc(100vh - 200px);
	}

	.card {
		background: var(--bg-secondary);
		border: 1px solid var(--border-color);
		border-radius: 8px;
	}
	.card-header {
		padding: 16px;
		border-bottom: 1px solid var(--border-color);
		display: flex; align-items: center; justify-content: space-between;
	}
	.card-title { font-size: 15px; font-weight: 500; color: var(--text-primary); overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
	.card-body { padding: 16px; overflow-y: auto; max-height: calc(100vh - 280px); }

	.trigger-items { display: flex; flex-direction: column; gap: 4px; }
	.trigger-item {
		display: flex; align-items: center; justify-content: space-between;
		padding: 10px 12px; border-radius: 6px;
		background: transparent; border: 1px solid transparent;
		cursor: pointer; text-align: left; width: 100%;
		transition: all 0.15s;
	}
	.trigger-item:hover { background: var(--bg-tertiary); }
	.trigger-item.active { background: var(--bg-tertiary); border-color: var(--accent-blue); }
	.trigger-name-row { display: flex; align-items: center; gap: 6px; min-width: 0; }
	.trigger-name { font-size: 13px; font-weight: 500; color: var(--text-primary); overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
	.trigger-type { font-size: 11px; color: var(--text-secondary); margin-top: 2px; }

	.fired-dot {
		width: 7px; height: 7px; border-radius: 50%;
		background: var(--border-color); flex-shrink: 0;
	}
	.fired-dot.lit {
		background: var(--accent-green);
		box-shadow: 0 0 6px rgba(63, 185, 80, 0.6);
	}

	.toggle-btn {
		padding: 2px 8px; border-radius: 4px; font-size: 11px;
		background: var(--bg-tertiary); border: 1px solid var(--border-color);
		color: var(--text-secondary); cursor: pointer; flex-shrink: 0;
	}
	.toggle-btn.enabled { background: var(--accent-green); color: white; border-color: var(--accent-green); }

	.editor-form { display: flex; flex-direction: column; gap: 16px; }
	.form-section { border-top: 1px solid var(--border-color); padding-top: 16px; }
	.form-section h4 { font-size: 13px; font-weight: 600; color: var(--text-primary); margin-bottom: 12px; }
	.form-group { display: flex; flex-direction: column; gap: 4px; margin-bottom: 12px; }
	.form-group label, .form-group .field-label { font-size: 12px; color: var(--text-secondary); }
	.form-group input, .form-group select {
		padding: 6px 8px; background: var(--bg-tertiary);
		border: 1px solid var(--border-color); border-radius: 4px;
		color: var(--text-primary); font-size: 13px;
	}
	.form-group input:focus, .form-group select:focus {
		outline: none; border-color: var(--accent-blue);
	}
	.field-hint { font-size: 11px; color: var(--text-secondary); }

	.value-with-pick { display: flex; gap: 6px; align-items: center; }
	.value-with-pick input { flex: 1; padding: 6px 8px; background: var(--bg-tertiary); border: 1px solid var(--border-color); border-radius: 4px; color: var(--text-primary); font-size: 13px; }
	.value-with-pick input:focus { outline: none; border-color: var(--accent-blue); }

	.pick-btn {
		display: inline-flex; align-items: center; gap: 4px;
		padding: 5px 8px; font-size: 12px; flex-shrink: 0;
		border: 1px solid var(--border-color); border-radius: 4px;
		background: var(--bg-tertiary); color: var(--text-secondary);
		cursor: pointer; white-space: nowrap;
	}
	.pick-btn:hover { background: var(--border-color); color: var(--text-primary); }

	.action-card {
		border: 1px solid var(--border-color);
		border-radius: 6px;
		padding: 8px 10px;
		margin-bottom: 8px;
		background: var(--bg-tertiary);
	}
	.action-head { display: flex; align-items: center; gap: 8px; }
	.action-index {
		font-size: 11px; color: var(--text-secondary);
		width: 18px; height: 18px; border-radius: 50%;
		border: 1px solid var(--border-color);
		display: flex; align-items: center; justify-content: center;
		flex-shrink: 0;
	}
	.action-head select {
		flex: 1; padding: 4px 6px; font-size: 12px;
		background: var(--bg-secondary); border: 1px solid var(--border-color);
		border-radius: 4px; color: var(--text-primary);
	}
	.action-ops { display: flex; gap: 2px; flex-shrink: 0; }
	.op-btn {
		padding: 2px 6px; font-size: 12px; line-height: 1.4;
		background: transparent; border: none; border-radius: 4px;
		color: var(--text-secondary); cursor: pointer;
	}
	.op-btn:hover:not(:disabled) { background: var(--border-color); color: var(--text-primary); }
	.op-btn:disabled { opacity: 0.35; cursor: not-allowed; }
	.op-btn.danger:hover { color: var(--accent-red); }

	.action-body { margin-top: 8px; }
	.action-fields { display: flex; gap: 8px; align-items: flex-end; flex-wrap: wrap; }
	.action-fields label {
		display: flex; flex-direction: column; gap: 2px;
		font-size: 11px; color: var(--text-secondary);
	}
	.action-fields label.grow { flex: 1; min-width: 160px; }
	.action-fields input {
		padding: 5px 7px; background: var(--bg-secondary);
		border: 1px solid var(--border-color); border-radius: 4px;
		color: var(--text-primary); font-size: 12px;
		width: 90px;
	}
	.action-fields label.grow input { width: 100%; }
	.action-fields input:focus { outline: none; border-color: var(--accent-blue); }

	.checkbox-label {
		display: flex; align-items: center; gap: 8px;
		font-size: 13px; color: var(--text-primary); cursor: pointer;
		margin-bottom: 12px;
	}

	.form-actions { display: flex; gap: 8px; padding-top: 16px; border-top: 1px solid var(--border-color); }

	.btn {
		display: inline-flex; align-items: center; gap: 6px;
		padding: 8px 16px; border: 1px solid var(--border-color);
		border-radius: 6px; background: var(--bg-tertiary);
		color: var(--text-primary); font-size: 14px; cursor: pointer;
		transition: all 0.2s;
	}
	.btn:hover { background: var(--border-color); }
	.btn-primary { background: var(--accent-green); color: white; border-color: var(--accent-green); }
	.btn-primary:hover { background: #2ea043; }
	.btn-danger { background: var(--accent-red); color: white; border-color: var(--accent-red); }
	.btn-danger:hover { background: #da3633; }
	.btn-sm { padding: 4px 10px; font-size: 12px; }

	.empty-state { text-align: center; padding: 40px 20px; color: var(--text-secondary); }
	.empty-state-icon { font-size: 36px; margin-bottom: 12px; opacity: 0.5; }
</style>
