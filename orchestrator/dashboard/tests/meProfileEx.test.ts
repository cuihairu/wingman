/**
 * me.ts normalization fault tolerance: permission entries that are null / lack
 * resource / have non-array actions.
 */
import { request } from '@umijs/max';
import * as me from '@/services/api/me';

const mockedRequest = request as unknown as jest.Mock;

beforeEach(() => {
  mockedRequest.mockReset();
});

describe('getMyPermissions fault tolerance', () => {
  it('safely falls back for null entries and missing resource/actions fields', async () => {
    mockedRequest.mockResolvedValueOnce({
      admin: true,
      roles: ['admin'],
      permissions: [null, { actions: ['read'] }, { resource: 'agent', actions: null }],
    });

    const resp = await me.getMyPermissions({ gameId: 'g1', env: 'prod' });

    expect(resp.admin).toBe(true);
    expect(resp.permissions).toHaveLength(3);
    // null entry: resource falls back to empty string, actions to empty array
    expect(resp.permissions[0]).toEqual({
      resource: '',
      actions: [],
      gameId: undefined,
      env: undefined,
    });
    // missing resource: falls back to empty string
    expect(resp.permissions[1]).toMatchObject({ resource: '', actions: ['read'] });
    // actions not an array: falls back to empty array
    expect(resp.permissions[2]).toMatchObject({ resource: 'agent', actions: [] });
  });
});
