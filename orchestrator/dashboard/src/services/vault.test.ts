/**
 * Vault service tests: endpoints/methods/payload shapes + error propagation + empty-list fallback.
 * Encryption and lifecycle semantics are covered on the backend (Go vault_test.go); here we pin only
 * the shape the frontend speaks — a wrong endpoint is the only mistake this layer can make.
 */
import { request } from '@umijs/max';
import {
  changeVaultPassword,
  deleteVaultCredential,
  exportVaultBundle,
  getVaultStatus,
  listVaultCredentials,
  lockVault,
  saveVaultCredential,
  setupVault,
  unlockVault,
} from './vault';

jest.mock('@umijs/max', () => ({
  request: jest.fn(),
}));

const mockedRequest = request as jest.MockedFunction<typeof request>;

describe('services/vault', () => {
  beforeEach(() => {
    mockedRequest.mockReset();
  });

  it('getVaultStatus GET status', async () => {
    mockedRequest.mockResolvedValueOnce({
      success: true,
      data: { configured: true, unlocked: false, autoLockAfterS: 1800 },
    });
    const status = await getVaultStatus();
    expect(status.configured).toBe(true);
    expect(mockedRequest).toHaveBeenCalledWith('/api/remote/vault/status', { method: 'GET' });
  });

  it('setup/unlock/lock/changePassword endpoints and payloads', async () => {
    mockedRequest.mockResolvedValue({ success: true, data: {} });
    await setupVault('master-pass');
    expect(mockedRequest).toHaveBeenLastCalledWith('/api/remote/vault/setup', {
      method: 'POST',
      data: { masterPassword: 'master-pass' },
    });
    await unlockVault('master-pass');
    expect(mockedRequest).toHaveBeenLastCalledWith('/api/remote/vault/unlock', {
      method: 'POST',
      data: { masterPassword: 'master-pass' },
    });
    await lockVault();
    expect(mockedRequest).toHaveBeenLastCalledWith('/api/remote/vault/lock', { method: 'POST' });
    await changeVaultPassword('old-pass-1', 'new-pass-1');
    expect(mockedRequest).toHaveBeenLastCalledWith('/api/remote/vault/change-password', {
      method: 'POST',
      data: { currentPassword: 'old-pass-1', newPassword: 'new-pass-1' },
    });
  });

  it('saveVaultCredential PUT credentials (empty secret fields = relabel while keeping old values)', async () => {
    mockedRequest.mockResolvedValue({ success: true, data: { id: 7 } });
    await saveVaultCredential({
      agentId: 'ag1',
      protocol: 'ssh',
      port: 22,
      label: 'workstation',
      username: 'bob',
    });
    expect(mockedRequest).toHaveBeenCalledWith('/api/remote/vault/credentials', {
      method: 'PUT',
      data: { agentId: 'ag1', protocol: 'ssh', port: 22, label: 'workstation', username: 'bob' },
    });
  });

  it('deleteVaultCredential DELETE by id', async () => {
    mockedRequest.mockResolvedValue({ success: true });
    await deleteVaultCredential(9);
    expect(mockedRequest).toHaveBeenCalledWith('/api/remote/vault/credentials/9', {
      method: 'DELETE',
    });
  });

  it('exportVaultBundle must include confirm=true (privacy default: export requires explicit confirmation)', async () => {
    mockedRequest.mockResolvedValue({ success: true, data: { format: 'wingman-vault-v1' } });
    await exportVaultBundle();
    expect(mockedRequest).toHaveBeenCalledWith('/api/remote/vault/export', {
      method: 'GET',
      params: { confirm: 'true' },
    });
  });

  it('listVaultCredentials falls back to an empty array for missing data', async () => {
    mockedRequest.mockResolvedValueOnce({ success: true });
    await expect(listVaultCredentials()).resolves.toEqual([]);
  });

  it('propagates the server error message on a failed response', async () => {
    mockedRequest.mockResolvedValueOnce({ success: false, error: 'vault locked' });
    await expect(listVaultCredentials()).rejects.toThrow('vault locked');
  });
});
