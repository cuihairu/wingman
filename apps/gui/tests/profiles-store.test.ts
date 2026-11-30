import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest';
import { get } from 'svelte/store';

type ProfilesModule = Awaited<typeof import('$lib/stores/profiles')>;
type GameProfile = ProfilesModule['GameProfile'];

const INVOKE_KEY = '__TAURI_INVOKE__';

async function fresh(): Promise<ProfilesModule> {
	vi.resetModules();
	return import('$lib/stores/profiles');
}

describe('profiles store (dev mode, no __TAURI_INVOKE__)', () => {
	beforeEach(() => {
		delete (window as any)[INVOKE_KEY];
	});

	it('create adds a profile with default hotkeys, the first is auto-activated, later ones do not change the active item', async () => {
		const { profiles } = await fresh();
		const id1 = await profiles.create('配置 A'); // i18n-keep
		expect(id1).toMatch(/^profile_\d+_[0-9a-z]+$/);
		let list = get(profiles);
		expect(list).toHaveLength(1);
		expect(list[0]).toMatchObject({
			name: '配置 A', // i18n-keep
			version: '1.0',
			hotkeys: { start: ['F5'], stop: ['F6'], pause: ['F7'], emergencyStop: ['F12'] },
		});
		expect(get(profiles.activeId)).toBe(id1);

		const id2 = await profiles.create('配置 B'); // i18n-keep
		expect(get(profiles.activeId)).toBe(id1);
		expect(id2).not.toBe(id1);
	});

	it('remove deletes a profile; removing the active one switches to the first remaining', async () => {
		const { profiles } = await fresh();
		const id1 = await profiles.create('A');
		const id2 = await profiles.create('B');
		await profiles.remove(id1);
		expect(get(profiles).map(p => p.id)).toEqual([id2]);
		expect(get(profiles.activeId)).toBe(id2);

		await profiles.remove(id2);
		expect(get(profiles)).toHaveLength(0);
		expect(get(profiles.activeId)).toBe('');
	});

	it('removing an inactive profile does not affect the active state', async () => {
		const { profiles } = await fresh();
		const id1 = await profiles.create('A');
		const id2 = await profiles.create('B');
		await profiles.remove(id2);
		expect(get(profiles.activeId)).toBe(id1);
	});

	it('update overrides by id and fills default hotkeys', async () => {
		const { profiles } = await fresh();
		const id = await profiles.create('A');
		await profiles.update({
			id,
			name: 'A2',
			version: '2.0',
			description: 'd',
			window: { title: 't', className: '', processName: '', exactMatch: false, fullscreen: false },
			colors: [],
			images: [],
			triggers: [],
			scripts: [],
			hotkeys: undefined as any,
			settings: {},
		});
		const item = get(profiles)[0];
		expect(item.name).toBe('A2');
		expect(item.hotkeys.start).toEqual(['F5']);
	});

	it('setActive switches the active profile', async () => {
		const { profiles } = await fresh();
		const id1 = await profiles.create('A');
		const id2 = await profiles.create('B');
		expect(get(profiles.activeId)).toBe(id1);
		await profiles.setActive(id2);
		expect(get(profiles.activeId)).toBe(id2);
	});

	it('exportToJson serializes the target profile and returns an empty string when not found', async () => {
		const { profiles } = await fresh();
		const id = await profiles.create('A');
		const json = await profiles.exportToJson(id);
		expect(JSON.parse(json).name).toBe('A');
		await expect(profiles.exportToJson('ghost')).resolves.toBe('');
	});

	it('importFromJson: adds a new one, replaces by id, and returns false for invalid JSON', async () => {
		const { profiles } = await fresh();
		const ok = await profiles.importFromJson(JSON.stringify({
			id: 'p1', name: 'Imported Profile', version: '1.0', description: '',
			window: { title: '', className: '', processName: '', exactMatch: false, fullscreen: false },
			colors: [], images: [], triggers: [], scripts: [], settings: {},
		}));
		expect(ok).toBe(true);
		expect(get(profiles)).toHaveLength(1);

		const replaced = await profiles.importFromJson(JSON.stringify({
			id: 'p1', name: 'Overwritten Profile', version: '1.1', description: '',
			window: { title: '', className: '', processName: '', exactMatch: false, fullscreen: false },
			colors: [], images: [], triggers: [], scripts: [], settings: {},
		}));
		expect(replaced).toBe(true);
		expect(get(profiles)).toHaveLength(1);
		expect(get(profiles)[0].name).toBe('Overwritten Profile');

		await expect(profiles.importFromJson('{bad json')).resolves.toBe(false);
	});

	it('loadDevData fills two sample profiles and activates the first', async () => {
		const { profiles, activeProfile } = await fresh();
		profiles.loadDevData();
		expect(get(profiles).map(p => p.id)).toEqual(['default', 'game1']);
		expect(get(activeProfile)?.name).toBe('默认配置'); // i18n-keep
	});

	it('load/loadActive are no-ops in dev mode', async () => {
		const { profiles } = await fresh();
		await expect(profiles.load()).resolves.toBeUndefined();
		await expect(profiles.loadActive()).resolves.toBeUndefined();
		expect(get(profiles)).toHaveLength(0);
	});

	it('activeProfile derived: returns the active profile when present, otherwise null', async () => {
		const { profiles, activeProfile } = await fresh();
		expect(get(activeProfile)).toBeNull();
		const id = await profiles.create('A');
		expect(get(activeProfile)?.id).toBe(id);
		await profiles.remove(id);
		expect(get(activeProfile)).toBeNull();
	});
});

describe('profiles store (invoke mode)', () => {
	let invokeMock: ReturnType<typeof vi.fn>;

	beforeEach(async () => {
		invokeMock = vi.fn();
		(window as any)[INVOKE_KEY] = invokeMock;
	});

	afterEach(() => {
		delete (window as any)[INVOKE_KEY];
	});

	it('load fetches profiles and fills default hotkeys; failures are silent', async () => {
		const { profiles } = await fresh();
		invokeMock.mockResolvedValueOnce([{ id: 'p1', name: 'P1' }]);
		await profiles.load();
		expect(invokeMock).toHaveBeenCalledWith('get_profiles');
		expect(get(profiles)[0].hotkeys.emergencyStop).toEqual(['F12']);

		invokeMock.mockRejectedValue(new Error('down'));
		await expect(profiles.load()).resolves.toBeUndefined();
	});

	it('loadActive reads the active profile id; keeps the current one on missing id or failure', async () => {
		const { profiles } = await fresh();
		invokeMock.mockResolvedValueOnce({ id: 'p9' });
		await profiles.loadActive();
		expect(get(profiles.activeId)).toBe('p9');

		invokeMock.mockResolvedValueOnce({});
		await profiles.loadActive();
		expect(get(profiles.activeId)).toBe('p9');

		invokeMock.mockRejectedValue(new Error('down'));
		await expect(profiles.loadActive()).resolves.toBeUndefined();
	});

	it('setActive updates local state only when the backend call succeeds', async () => {
		const { profiles } = await fresh();
		invokeMock.mockResolvedValueOnce(null);
		await profiles.setActive('p1');
		expect(invokeMock).toHaveBeenCalledWith('set_active_profile', { id: 'p1' });
		expect(get(profiles.activeId)).toBe('p1');

		invokeMock.mockRejectedValueOnce(new Error('denied'));
		await profiles.setActive('p2');
		expect(get(profiles.activeId)).toBe('p1');
	});

	it('create calls the backend and reloads; returns an empty string on failure', async () => {
		const { profiles } = await fresh();
		invokeMock.mockImplementation(async (cmd: string) => {
			if (cmd === 'create_profile') return 'new-id';
			if (cmd === 'get_profiles') return [{ id: 'new-id', name: 'N' }];
			return null;
		});
		await expect(profiles.create('N')).resolves.toBe('new-id');
		expect(invokeMock).toHaveBeenCalledWith('create_profile', { name: 'N' });
		expect(get(profiles)).toHaveLength(1);

		invokeMock.mockRejectedValue(new Error('fail'));
		await expect(profiles.create('X')).resolves.toBe('');
	});

	it('remove/update call the backend and refresh; failures are silent', async () => {
		const { profiles } = await fresh();
		invokeMock.mockImplementation(async (cmd: string) => {
			if (cmd === 'get_profiles') return [{ id: 'p1', name: 'P1' }];
			return null;
		});
		await profiles.load();
		await profiles.remove('p1');
		expect(invokeMock).toHaveBeenCalledWith('delete_profile', { id: 'p1' });
		expect(get(profiles)).toHaveLength(1); // the mock does not really delete

		const profile = get(profiles)[0];
		await profiles.update({ ...profile, name: 'P1x' } as GameProfile);
		expect(invokeMock).toHaveBeenCalledWith('update_profile', { profile: { ...profile, name: 'P1x' } });

		invokeMock.mockRejectedValueOnce(new Error('down'));
		await expect(profiles.remove('p1')).resolves.toBeUndefined();
	});

	it('exportToJson goes through the backend; returns an empty string on failure', async () => {
		const { profiles } = await fresh();
		invokeMock.mockResolvedValueOnce('{"id":"p1"}');
		await expect(profiles.exportToJson('p1')).resolves.toBe('{"id":"p1"}');
		expect(invokeMock).toHaveBeenCalledWith('export_profile_json', { id: 'p1' });

		invokeMock.mockRejectedValueOnce(new Error('down'));
		await expect(profiles.exportToJson('p1')).resolves.toBe('');
	});

	it('importFromJson goes through the backend and refreshes; returns false on failure', async () => {
		const { profiles } = await fresh();
		invokeMock.mockImplementation(async (cmd: string) => {
			if (cmd === 'import_profile_json') return null;
			if (cmd === 'get_profiles') return [{ id: 'imported', name: 'I' }];
			return null;
		});
		await expect(profiles.importFromJson('{"id":"imported"}')).resolves.toBe(true);
		expect(get(profiles)).toHaveLength(1);

		invokeMock.mockRejectedValueOnce(new Error('bad'));
		await expect(profiles.importFromJson('{}')).resolves.toBe(false);
	});
});
