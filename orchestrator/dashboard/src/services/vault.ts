/**
 * Secret vault service (encrypted remote credential storage + quick use
 * when connecting).
 * @description Backend: orchestrator/server internal/handlers/vault.go. The
 *              master password derives a KEK via PBKDF2 that wraps the
 *              per-user DEK; while unlocked the DEK stays in server memory
 *              (auto re-locks after 30 minutes idle); list/export never
 *              release plaintext.
 */

import { request } from '@umijs/max';
import type { RemoteProtocol } from '@/components/RemoteDesktop/types';
import type { ApiResponse } from './wingman';

/** Vault status (probes saved credentials and unlock state when the modal opens) */
export interface VaultStatus {
  /** Whether a master password has been set (false = first use requires setup) */
  configured: boolean;
  /** Whether currently unlocked (save/fetch are unavailable while locked) */
  unlocked: boolean;
  /** Unlock expiry time (RFC3339; empty while locked) */
  unlockedUntil?: string;
  /** Idle auto-lock timeout in seconds */
  autoLockAfterS: number;
}

/** Metadata of one saved credential (no ciphertext — neither plaintext nor ciphertext leaves the server) */
export interface VaultEntryMeta {
  id: number;
  agentId: string;
  protocol: RemoteProtocol;
  port: number;
  label: string;
  username: string;
  domain?: string;
  hasPassword: boolean;
  hasSecret: boolean;
  updatedAt: string;
}

/** Save input (agentId + protocol required; empty secret fields = keep the old value) */
export interface VaultSaveInput {
  agentId: string;
  protocol: RemoteProtocol;
  /** 0/absent = protocol default port (normalized server-side) */
  port?: number;
  label?: string;
  username?: string;
  domain?: string;
  password?: string;
  privateKey?: string;
}

async function vaultRequest<T>(
  url: string,
  options: { method: string; data?: unknown; params?: Record<string, string> } = {
    method: 'GET',
  },
): Promise<T> {
  const res = await request<ApiResponse<T>>(url, options);
  if (!res?.success) {
    throw new Error(res?.error || '保险箱请求失败'); // i18n-keep: user-visible error message
  }
  // Missing data only occurs on "success but no payload" endpoints (lock/
  // changePassword); callers consume the undefined as Promise<void>
  return res.data as T;
}

/** Vault status */
export function getVaultStatus(): Promise<VaultStatus> {
  return vaultRequest<VaultStatus>('/api/remote/vault/status');
}

/** First-time master password setup (setting unlocks immediately); returns 409 if already set */
export function setupVault(masterPassword: string): Promise<{ unlockedUntil: string }> {
  return vaultRequest<{ unlockedUntil: string }>('/api/remote/vault/setup', {
    method: 'POST',
    data: { masterPassword },
  });
}

/** Change the master password (DEK re-wrapped; saved credentials unaffected) */
export function changeVaultPassword(currentPassword: string, newPassword: string): Promise<void> {
  return vaultRequest<void>('/api/remote/vault/change-password', {
    method: 'POST',
    data: { currentPassword, newPassword },
  });
}

/** Unlock (master password check; wrong password returns 401) */
export function unlockVault(masterPassword: string): Promise<{ unlockedUntil: string }> {
  return vaultRequest<{ unlockedUntil: string }>('/api/remote/vault/unlock', {
    method: 'POST',
    data: { masterPassword },
  });
}

/** Lock (idempotent): immediately discards the DEK held in server memory */
export function lockVault(): Promise<void> {
  return vaultRequest<void>('/api/remote/vault/lock', { method: 'POST' });
}

/** Credential list (metadata) */
export function listVaultCredentials(): Promise<VaultEntryMeta[]> {
  return vaultRequest<VaultEntryMeta[]>('/api/remote/vault/credentials').then((data) => data || []);
}

/** Save/update one credential (requires unlock; saving the same target again updates it) */
export function saveVaultCredential(entry: VaultSaveInput): Promise<VaultEntryMeta> {
  return vaultRequest<VaultEntryMeta>('/api/remote/vault/credentials', {
    method: 'PUT',
    data: entry,
  });
}

/** Delete one credential (requires unlock) */
export function deleteVaultCredential(id: number): Promise<void> {
  return vaultRequest<void>(`/api/remote/vault/credentials/${id}`, { method: 'DELETE' });
}

/**
 * Export the vault ciphertext bundle (requires unlock + explicit
 * confirmation). The contents are ciphertext encrypted under the master
 * password and contain no plaintext credentials — privacy by default:
 * credentials never leave this machine; export demands explicit consent.
 */
export function exportVaultBundle(): Promise<Record<string, unknown>> {
  return vaultRequest<Record<string, unknown>>('/api/remote/vault/export', {
    method: 'GET',
    params: { confirm: 'true' },
  });
}
