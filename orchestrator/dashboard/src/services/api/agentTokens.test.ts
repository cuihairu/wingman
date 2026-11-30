/**
 * Agent-token service tests: endpoints, methods, and payload shapes (same approach as vault.test.ts —
 * a wrong endpoint is the only mistake this layer can make; create/revoke semantics are covered on the Go side).
 */
import { fetchJSON } from '@/services/core/http';
import { createAgentToken, listAgentTokens, revokeAgentToken } from './agentTokens';

jest.mock('@/services/core/http', () => ({
  fetchJSON: jest.fn(),
}));

const mockedFetch = fetchJSON as jest.MockedFunction<typeof fetchJSON>;

describe('services/api/agentTokens', () => {
  beforeEach(() => {
    mockedFetch.mockReset();
  });

  it('listAgentTokens GET /api/agent-tokens with an empty-data fallback', async () => {
    mockedFetch.mockResolvedValueOnce({ success: true, data: [] });
    const list = await listAgentTokens();
    expect(list).toEqual([]);
    expect(mockedFetch).toHaveBeenCalledWith('/api/agent-tokens', { method: 'GET' });

    mockedFetch.mockResolvedValueOnce({ success: true, data: undefined as any });
    expect(await listAgentTokens()).toEqual([]);
  });

  it('createAgentToken POST payload shape with plaintext and record passed through', async () => {
    const payload = { token: 'wt_abc', record: { ID: 1, label: 'p8', prefix: 'wt_abc' } };
    mockedFetch.mockResolvedValueOnce({ success: true, data: payload });
    const result = await createAgentToken('p8', 'agent-pixel-8');
    expect(result.token).toBe('wt_abc');
    expect(mockedFetch).toHaveBeenCalledWith('/api/agent-tokens', {
      method: 'POST',
      body: JSON.stringify({ label: 'p8', agentId: 'agent-pixel-8' }),
    });
  });

  it('revokeAgentToken DELETE path carries the id', async () => {
    mockedFetch.mockResolvedValueOnce({ success: true, data: { revoked: true } });
    expect(await revokeAgentToken(7)).toEqual({ revoked: true });
    expect(mockedFetch).toHaveBeenCalledWith('/api/agent-tokens/7', { method: 'DELETE' });
  });
});
