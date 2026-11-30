/**
 * Fallback branches in a windowless (Node/SSR) environment:
 * - stores/scope: read/write skips localStorage, event dispatch skips window
 * - services/core/http: getToken skipped, createEventSource/buildDownloadUrl fall back to http://localhost
 *
 * @jest-environment node
 */
let scope: typeof import('@/stores/scope');
let http: typeof import('@/services/core/http');

beforeAll(async () => {
  scope = await import('@/stores/scope');
  http = await import('@/services/core/http');
});

describe('windowless environment (typeof window === "undefined")', () => {
  it('scope module load and read/write touch neither storage nor DOM events', () => {
    // hydrateScope at module load safely falls back to an empty scope when window is absent
    expect(scope.getScope()).toEqual({});

    const listener = jest.fn();
    const unsub = scope.subscribeScope(listener);
    expect(() => scope.setScope({ gameId: 'srv', env: 'prod' })).not.toThrow();
    expect(scope.getScope()).toEqual({ gameId: 'srv', env: 'prod' });
    expect(listener).toHaveBeenCalledWith({ gameId: 'srv', env: 'prod' });
    unsub();
  });

  it('fetchJSON sends no Authorization / scope headers when window is absent', async () => {
    scope.setScope({ gameId: undefined, env: undefined }, { persist: false, emit: false });

    const fetchMock = jest.fn(async () => ({
      ok: true,
      status: 200,
      json: async () => ({ ok: 1 }),
    }));
    (global as any).fetch = fetchMock;

    await http.fetchJSON('/api/x');

    const headers = new Headers(fetchMock.mock.calls[0][1].headers);
    expect(headers.has('Authorization')).toBe(false);
    expect(headers.has('X-Game-ID')).toBe(false);
    expect(headers.has('X-Env')).toBe(false);
    expect(headers.get('Accept')).toBe('application/json');

    delete (global as any).fetch;
  });

  it('createEventSource / buildDownloadUrl fall back to the http://localhost origin', () => {
    class FakeEventSource {
      url: string;
      constructor(url: string) {
        this.url = url;
      }
    }
    (global as any).EventSource = FakeEventSource;

    const es = http.createEventSource('/api/stream', { params: { gameId: 'g9' } });
    expect(es.url).toBe('http://localhost/api/stream?gameId=g9');

    const dl = http.buildDownloadUrl('/api/export', { kind: 'csv' });
    expect(dl).toBe('http://localhost/api/export?kind=csv');

    delete (global as any).EventSource;
  });
});
