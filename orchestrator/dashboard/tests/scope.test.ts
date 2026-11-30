/**
 * scope.ts state store: read/write, persist toggles, event broadcast,
 * subscribe unsubscribe, hydrate.
 */

let scopeModule: typeof import('@/stores/scope');

const localStorageMock = {
  getItem: jest.fn(),
  setItem: jest.fn(),
  removeItem: jest.fn(),
  clear: jest.fn(),
};

describe('scope store', () => {
  beforeAll(async () => {
    Object.defineProperty(window, 'localStorage', { value: localStorageMock, configurable: true });
    scopeModule = await import('@/stores/scope');
  });

  beforeEach(() => {
    jest.clearAllMocks();
    // Reset the module-level cached state (setScope is a merge semantic, so fields must be explicitly cleared)
    scopeModule.setScope({ gameId: undefined, env: undefined }, { persist: false, emit: false });
  });

  it('setScope persists by default and broadcasts events', () => {
    const listener = jest.fn();
    const unsub = scopeModule.subscribeScope(listener);
    const eventListener = jest.fn();
    window.addEventListener('scope:change', eventListener);

    const next = scopeModule.setScope({ gameId: 'g1', env: 'prod' });

    expect(next).toEqual({ gameId: 'g1', env: 'prod' });
    expect(scopeModule.getScope()).toEqual({ gameId: 'g1', env: 'prod' });
    expect(localStorageMock.setItem).toHaveBeenCalledWith('game_id', 'g1');
    expect(localStorageMock.setItem).toHaveBeenCalledWith('env', 'prod');
    expect(listener).toHaveBeenCalledWith({ gameId: 'g1', env: 'prod' });
    expect(eventListener).toHaveBeenCalledTimes(1);
    expect((eventListener.mock.calls[0][0] as CustomEvent).detail).toEqual({
      gameId: 'g1',
      env: 'prod',
    });

    window.removeEventListener('scope:change', eventListener);
    unsub();
  });

  it('persist=false / emit=false disables persistence and broadcast', () => {
    const listener = jest.fn();
    scopeModule.subscribeScope(listener);
    const eventListener = jest.fn();
    window.addEventListener('scope:change', eventListener);

    scopeModule.setScope({ gameId: 'g2' }, { persist: false, emit: false });

    expect(localStorageMock.setItem).not.toHaveBeenCalled();
    expect(listener).not.toHaveBeenCalled();
    expect(eventListener).not.toHaveBeenCalled();

    window.removeEventListener('scope:change', eventListener);
  });

  it('setting only some fields keeps the remaining fields (merge semantic)', () => {
    scopeModule.setScope({ gameId: 'keep', env: 'e1' }, { persist: false, emit: false });
    scopeModule.setScope({ env: 'e2' }, { persist: false, emit: false });
    expect(scopeModule.getScope()).toEqual({ gameId: 'keep', env: 'e2' });
  });

  it('persists only existing fields', () => {
    jest.clearAllMocks();
    scopeModule.setScope({ env: 'only-env' });
    expect(localStorageMock.setItem).toHaveBeenCalledTimes(1);
    expect(localStorageMock.setItem).toHaveBeenCalledWith('env', 'only-env');
  });

  it('skips writing when the env field is missing while persisting', () => {
    jest.clearAllMocks();
    scopeModule.setScope({ gameId: 'solo-game' });
    expect(localStorageMock.setItem).toHaveBeenCalledTimes(1);
    expect(localStorageMock.setItem).toHaveBeenCalledWith('game_id', 'solo-game');
  });

  it('hydrateScope restores from localStorage', () => {
    localStorageMock.getItem.mockImplementation((key: string) =>
      key === 'game_id' ? 'hg' : key === 'env' ? 'test' : null,
    );

    const restored = scopeModule.hydrateScope();
    expect(restored).toEqual({ gameId: 'hg', env: 'test' });
    expect(scopeModule.getScope()).toEqual({ gameId: 'hg', env: 'test' });
  });

  it('hydrateScope does not overwrite current state when storage is empty', () => {
    localStorageMock.getItem.mockReturnValue(null);
    scopeModule.setScope({ gameId: 'stay' }, { persist: false, emit: false });
    expect(scopeModule.hydrateScope()).toEqual({ gameId: 'stay' });
  });

  it('subscribeScope returns an unsubscribe function', () => {
    const listener = jest.fn();
    const unsub = scopeModule.subscribeScope(listener);
    unsub();
    scopeModule.setScope({ gameId: 'x' }, { persist: false, emit: true });
    expect(listener).not.toHaveBeenCalled();
  });

  it('hydrate safely falls back to an empty scope when reading storage throws', () => {
    localStorageMock.getItem.mockImplementation(() => {
      throw new Error('storage blocked');
    });
    expect(scopeModule.hydrateScope()).toEqual({});
  });

  it('setScope does not throw when persisting throws', () => {
    localStorageMock.setItem.mockImplementation(() => {
      throw new Error('quota exceeded');
    });
    expect(() => scopeModule.setScope({ gameId: 'q1' })).not.toThrow();
    expect(scopeModule.getScope()).toEqual({ gameId: 'q1' });
  });
});
