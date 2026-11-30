import { request } from '@umijs/max';
import {
  ApiResponse,
  asArray,
  asRecord,
  normalizeApiResponse,
  toNumber,
  toStrictNumber,
  stringList,
} from './types';

// ========== Teams (multi-agent collaboration, see "Team inbox push" in docs/architecture-decisions.md) ==========

// TeamView server-side team view (/api/teams output). Team runtime state is
// held in memory by the agent channel's TeamManager and is lost on service
// restart; this only reflects the current online view.
export interface TeamView {
  teamId: string;
  name: string;
  description: string;
  leaderId: string;
  /** Member ID list (expanded from a map; order not guaranteed) */
  members: string[];
  /** Team state (TeamManager lifecycle state) */
  state: string;
  createdAt: number;
  updatedAt: number;
  /** Member → bound device mapping (only returned by /api/teams/:teamId detail; absent = no bound device) */
  memberAgents?: Record<string, string>;
}

// normalizeTeam defensive normalization: falls back to defaults on missing fields/type drift
export function normalizeTeam(value: unknown): TeamView {
  const record = asRecord(value);
  const memberAgentsRaw = asRecord(record.memberAgents);
  const memberAgents: Record<string, string> = {};
  for (const [memberId, agentId] of Object.entries(memberAgentsRaw)) {
    if (typeof agentId === 'string') memberAgents[memberId] = agentId;
  }
  return {
    teamId: String(record.teamId ?? ''),
    name: String(record.name ?? ''),
    description: String(record.description ?? ''),
    leaderId: String(record.leaderId ?? ''),
    members: asArray(record.members).map(String),
    state: String(record.state ?? ''),
    createdAt: toNumber(record.createdAt),
    updatedAt: toNumber(record.updatedAt),
    // Only the detail endpoint carries memberAgents; list views omit the field
    // (so an empty object is not confused with absence)
    ...(Object.keys(memberAgentsRaw).length > 0 ? { memberAgents } : {}),
  };
}

// TeamMessageSummary per-member summary of a team push (POST /api/teams/:teamId/messages output)
export interface TeamMessageSummary {
  teamId: string;
  total: number;
  delivered: number;
  skipped: number;
  results: { memberId: string; agentId: string; delivered: boolean; skipped?: string }[];
}

export function normalizeTeamMessageSummary(value: unknown): TeamMessageSummary {
  const record = asRecord(value);
  return {
    teamId: String(record.teamId ?? ''),
    total: toNumber(record.total),
    delivered: toNumber(record.delivered),
    skipped: toNumber(record.skipped),
    results: asArray(record.results).map((item) => {
      const result = asRecord(item);
      return {
        memberId: String(result.memberId ?? ''),
        agentId: String(result.agentId ?? ''),
        delivered: Boolean(result.delivered),
        skipped: typeof result.skipped === 'string' ? result.skipped : undefined,
      };
    }),
  };
}

// getTeams team list (sorted by teamId ascending; requires agents:manage)
export async function getTeams() {
  const response = await request<ApiResponse<unknown[]>>('/api/teams', {
    method: 'GET',
  });
  return normalizeApiResponse(response, (data) => asArray(data).map(normalizeTeam));
}

// getTeam team detail (base fields + memberAgents member→device mapping)
export async function getTeam(teamId: string) {
  const response = await request<ApiResponse<unknown>>(`/api/teams/${teamId}`, {
    method: 'GET',
  });
  return normalizeApiResponse(response, (data) => normalizeTeam(data));
}

// pushTeamMessage team-wide inbox push (requires agents:manage; payload is a JSON object)
export async function pushTeamMessage(teamId: string, messageType: string, payload?: unknown) {
  return request<ApiResponse<TeamMessageSummary>>(`/api/teams/${teamId}/messages`, {
    method: 'POST',
    data: { messageType, ...(payload !== undefined ? { payload } : {}) },
  });
}

// Workflow management
