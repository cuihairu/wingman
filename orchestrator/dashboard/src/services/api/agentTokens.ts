import { fetchJSON } from '@/services/core/http';

// ========== Agent Registration Token Management (A3-P2, admin only by default) ==========

export interface AgentToken {
  ID: number;
  label: string;
  prefix: string;
  agentId: string;
  createdBy: string;
  createdAt: string;
  revokedAt?: string;
  lastSeenAt?: string;
}

export interface CreateAgentTokenResult {
  /** Plain-text token; only returned once in the issuance response */
  token: string;
  record: AgentToken;
}

export async function listAgentTokens(): Promise<AgentToken[]> {
  const resp = await fetchJSON<{ success: boolean; data: AgentToken[] }>(
    '/api/agent-tokens',
    { method: 'GET' },
  );
  return resp.data || [];
}

export async function createAgentToken(
  label: string,
  agentId = '',
): Promise<CreateAgentTokenResult> {
  const resp = await fetchJSON<{ success: boolean; data: CreateAgentTokenResult }>(
    '/api/agent-tokens',
    { method: 'POST', body: JSON.stringify({ label, agentId }) },
  );
  return resp.data;
}

export async function revokeAgentToken(
  id: number,
): Promise<{ revoked: boolean }> {
  const resp = await fetchJSON<{ success: boolean; data: { revoked: boolean } }>(
    `/api/agent-tokens/${id}`,
    { method: 'DELETE' },
  );
  return resp.data;
}
