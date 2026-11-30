/**
 * services/core/http.ts: fetchJSON header assembly (token/scope/Content-Type),
 * error throwing, 204/JSON parse failure fallbacks; createEventSource /
 * buildDownloadUrl parameter concatenation. Scope headers follow stores/scope.
 */
import { buildDownloadUrl, createEventSource, fetchJSON } from '@/services/core/http';
import { setScope } from '@/stores/scope';

const localStorageMock = {
  getItem: jest.fn(),
  setItem: jest.fn(),
  removeItem: jest.fn(),
  clear: jest.fn(),
};

const fetchMock = jest.fn();

class FakeEventSource {
  static instances: FakeEventSource[] = [];
  url: string;
  constructor(url: string) {
    this.url = url;
    FakeEventSource.instances.push(this);
  }
}

function jsonResponse(overrides: Partial<Response> = {}): Response {
  return {
    ok: true,
    status: 200,
    text: async () => '',
    json: async () => ({}),
    ...overrides,
  } as unknown as Response;
}

describe('fetchJSON', () => {
  beforeAll(() => {
    Object.defineProperty(window, 'localStorage', { value: localStorageMock, configurable: true });
    (global as any).EventSource = FakeEventSource;
  });

  beforeEach(() => {
    jest.clearAllMocks();
    (global as any).fetch = fetchMock;
    localStorageMock.getItem.mockImplementation((key: string) => (key === 'token' ? 'tk-1' : null));
    setScope({ gameId: 'g1', env: 'prod' }, { persist: false, emit: false });
  });

  it('assembles Authorization / X-Game-ID / X-Env / Accept / Content-Type headers', async () => {
    fetchMock.mockResolvedValueOnce(jsonResponse({ json: async () => ({ ok: 1 }) }));

    await fetchJSON('/api/admin/users', { body: JSON.stringify({ a: 1 }) });

    const [, init] = fetchMock.mock.calls[0];
    const headers = new Headers(init.headers);
    expect(headers.get('Authorization')).toBe('Bearer tk-1');
    expect(headers.get('X-Game-ID')).toBe('g1');
    expect(headers.get('X-Env')).toBe('prod');
    expect(headers.get('Accept')).toBe('application/json');
    expect(headers.get('Content-Type')).toBe('application/json');
  });

  it('omits scope headers for non-ASCII values', async () => {
    setScope({ gameId: 'café-game', env: 'prod' }, { persist: false, emit: false });

    fetchMock.mockResolvedValueOnce(jsonResponse());

    await fetchJSON('/api/x');

    const headers = new Headers(fetchMock.mock.calls[0][1].headers);
    expect(headers.has('X-Game-ID')).toBe(false);
    expect(headers.get('X-Env')).toBe('prod');
  });

  it('skipAuth / skipScopeHeaders disable the corresponding headers', async () => {
    fetchMock.mockResolvedValueOnce(jsonResponse());

    await fetchJSON('/api/x', { skipAuth: true, skipScopeHeaders: true });

    const headers = new Headers(fetchMock.mock.calls[0][1].headers);
    expect(headers.has('Authorization')).toBe(false);
    expect(headers.has('X-Game-ID')).toBe(false);
    expect(headers.has('X-Env')).toBe(false);
  });

  it('does not overwrite an existing Authorization header', async () => {
    fetchMock.mockResolvedValueOnce(jsonResponse());

    await fetchJSON('/api/x', { headers: { Authorization: 'Bearer manual' } });

    const headers = new Headers(fetchMock.mock.calls[0][1].headers);
    expect(headers.get('Authorization')).toBe('Bearer manual');
  });

  it('still sends the request with no token when localStorage throws', async () => {
    localStorageMock.getItem.mockImplementation(() => {
      throw new Error('blocked');
    });
    fetchMock.mockResolvedValueOnce(jsonResponse({ status: 204 }));

    const data = await fetchJSON('/api/x');
    expect(data).toBeUndefined();

    const headers = new Headers(fetchMock.mock.calls[0][1].headers);
    expect(headers.has('Authorization')).toBe(false);
  });

  it('throws an error with status and responseText for non-2xx responses', async () => {
    fetchMock.mockResolvedValueOnce(
      jsonResponse({ ok: false, status: 500, text: async () => 'boom' }),
    );

    await expect(fetchJSON('/api/x')).rejects.toMatchObject({
      message: 'boom',
      status: 500,
      responseText: 'boom',
    });
  });

  it('falls back to the default error message when text() fails', async () => {
    fetchMock.mockResolvedValueOnce(
      jsonResponse({
        ok: false,
        status: 502,
        text: async () => {
          throw new Error('no text');
        },
      }),
    );

    await expect(fetchJSON('/api/x')).rejects.toMatchObject({
      message: 'Request failed: 502',
      status: 502,
    });
  });

  it('returns undefined when json() parsing fails', async () => {
    fetchMock.mockResolvedValueOnce(
      jsonResponse({
        json: async () => {
          throw new Error('bad json');
        },
      }),
    );

    await expect(fetchJSON('/api/x')).resolves.toBeUndefined();
  });

  it('does not duplicate Content-Type when fetchJSON already has that header', async () => {
    fetchMock.mockResolvedValueOnce(jsonResponse());

    await fetchJSON('/api/x', {
      headers: { 'Content-Type': 'text/plain' },
      body: JSON.stringify({ a: 1 }),
    });

    const headers = new Headers(fetchMock.mock.calls[0][1].headers);
    expect(headers.get('Content-Type')).toBe('text/plain');
  });

  it('does not overwrite Accept when fetchJSON already has that header', async () => {
    fetchMock.mockResolvedValueOnce(jsonResponse());

    await fetchJSON('/api/x', { headers: { Accept: 'text/html' } });

    const headers = new Headers(fetchMock.mock.calls[0][1].headers);
    expect(headers.get('Accept')).toBe('text/html');
  });
});

describe('createEventSource', () => {
  beforeAll(() => {
    (global as any).EventSource = FakeEventSource;
  });

  beforeEach(() => {
    FakeEventSource.instances = [];
    localStorageMock.getItem.mockImplementation((key: string) => (key === 'token' ? 'tk-2' : null));
  });

  it('merges params and appends the token', () => {
    createEventSource('/api/stream', { params: { gameId: 'g1', size: 20 } });

    const url = FakeEventSource.instances[0].url;
    const params = new URL(url, 'http://localhost:8000').searchParams;
    expect(params.get('gameId')).toBe('g1');
    expect(params.get('size')).toBe('20');
    expect(params.get('token')).toBe('tk-2');
  });

  it('skips undefined/null params; attachToken=false omits the token', () => {
    createEventSource('/api/stream', {
      params: { gameId: undefined, env: null as unknown as string },
      attachToken: false,
    });

    const params = new URL(FakeEventSource.instances[0].url, 'http://localhost:8000').searchParams;
    expect(params.has('gameId')).toBe(false);
    expect(params.has('env')).toBe(false);
    expect(params.has('token')).toBe(false);
  });

  it('uses path query parameters directly when opts is absent', () => {
    createEventSource('/api/stream?kind=all');

    const params = new URL(FakeEventSource.instances[0].url, 'http://localhost:8000').searchParams;
    expect(params.get('kind')).toBe('all');
    expect(params.get('token')).toBe('tk-2');
  });

  it('omits the token param when there is no local token', () => {
    localStorageMock.getItem.mockReturnValue(null);
    createEventSource('/api/stream');

    const params = new URL(FakeEventSource.instances[0].url, 'http://localhost:8000').searchParams;
    expect(params.has('token')).toBe(false);
  });
});

describe('buildDownloadUrl', () => {
  it('joins query parameters and filters out undefined/null', () => {
    const url = buildDownloadUrl('/api/export', { kind: 'csv', page: 2, empty: undefined });
    const params = new URL(url, 'http://localhost:8000').searchParams;
    expect(params.get('kind')).toBe('csv');
    expect(params.get('page')).toBe('2');
    expect(params.has('empty')).toBe(false);
  });

  it('returns unchanged when there are no parameters', () => {
    const url = buildDownloadUrl('/api/export');
    expect(new URL(url, 'http://localhost:8000').pathname).toBe('/api/export');
  });
});

describe('fetchJSON storage error degradation', () => {
  it('getToken catches when localStorage read throws; the request still goes out', async () => {
    const spy = jest.spyOn(Storage.prototype, 'getItem').mockImplementation(() => {
      throw new Error('storage disabled');
    });
    try {
      jest.clearAllMocks(); // fetchMock is shared across the file; clear call records from earlier cases
      fetchMock.mockResolvedValue(jsonResponse());
      await expect(fetchJSON('/api/ping')).resolves.toEqual({});
      expect(fetchMock).toHaveBeenCalledTimes(1);
      const headers = new Headers(fetchMock.mock.calls[0][1].headers);
      expect(headers.get('Authorization')).toBeNull();
    } finally {
      spy.mockRestore();
    }
  });
});
