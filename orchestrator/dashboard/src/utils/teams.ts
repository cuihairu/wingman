/**
 * Pure function utilities for the Teams page (see src/utils/agents.test.ts for the same test conventions)
 */

import type { TeamView } from '@/services/wingman';

// TeamMemberRow: a display row after the memberAgents mapping is merged into the members list
export interface TeamMemberRow {
  memberId: string;
  /** Bound device ID; empty string = no device bound (inbox pushes skip these) */
  agentId: string;
  bound: boolean;
  /** Whether this member is the team leader (when admin creates a team, the leader is listed as a member with an empty agentID) */
  leader: boolean;
}

// buildMemberRows merges the member list with the member-to-device mapping, sorted by memberId
// ascending; a non-empty agentId counts as bound. If the detail API omits memberAgents,
// all members are shown as unbound.
export function buildMemberRows(team: TeamView): TeamMemberRow[] {
  const agents = team.memberAgents ?? {};
  return [...team.members]
    .sort((a, b) => a.localeCompare(b))
    .map((memberId) => {
      const agentId = agents[memberId] ?? '';
      return { memberId, agentId, bound: agentId !== '', leader: memberId === team.leaderId };
    });
}

// sortTeamsByTeamId sorts by teamId ascending (the server already sorts; this is a
// front-end fallback for local state changes)
export function sortTeamsByTeamId(teams: TeamView[]): TeamView[] {
  return [...teams].sort((a, b) => a.teamId.localeCompare(b.teamId));
}
