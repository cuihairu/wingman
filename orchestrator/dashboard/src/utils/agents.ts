import type { AgentInfo } from '@/services/wingman';

/**
 * Pure functions for the device view (Dashboard: grouping / batch dispatch / status dashboard).
 * Grouping and platform statistics logic extracted from pages/Agents is centralized
 * here so the view layer can be unit tested.
 */

/** A single group in the tag-grouped view; tag=null means "ungrouped" (agents with no tags) */
export interface AgentTagGroup {
  tag: string | null;
  agents: AgentInfo[];
}

/**
 * Group by tag: an agent can belong to multiple tag groups (tags are not mutually exclusive).
 * Untagged agents go into the tag=null "ungrouped" group, always placed last.
 * Group names are sorted ascending (localeCompare); within a group the input order is
 * preserved (the list is already in API return order).
 */
export function groupAgentsByTag(agents: AgentInfo[]): AgentTagGroup[] {
  const groups = new Map<string, AgentInfo[]>();
  const untagged: AgentInfo[] = [];

  for (const agent of agents) {
    const tags = agent.tags ?? [];
    if (tags.length === 0) {
      untagged.push(agent);
      continue;
    }
    for (const tag of tags) {
      const members = groups.get(tag) ?? [];
      members.push(agent);
      groups.set(tag, members);
    }
  }

  const grouped: AgentTagGroup[] = Array.from(groups.entries())
    .sort((a, b) => a[0].localeCompare(b[0]))
    .map(([tag, members]) => ({ tag, agents: members }));

  if (untagged.length > 0) {
    grouped.push({ tag: null, agents: untagged });
  }
  return grouped;
}

/** Platform-dimension statistics entry (desktop / android / ios) */
export interface AgentPlatformCount {
  platform: string;
  count: number;
}

/**
 * Platform dimension of the status dashboard: count by platform, with a missing
 * platform falling back to desktop (same convention as the page's PlatformTag:
 * legacy agents that did not report a platform are treated as desktop).
 * Sorted by count descending (ties broken by platform name ascending) so the
 * dashboard highlights the main device types.
 */
export function countByPlatform(agents: AgentInfo[]): AgentPlatformCount[] {
  const counts = new Map<string, number>();
  for (const agent of agents) {
    const platform = agent.platform || 'desktop';
    counts.set(platform, (counts.get(platform) ?? 0) + 1);
  }
  return Array.from(counts.entries())
    .map(([platform, count]) => ({ platform, count }))
    .sort((a, b) => b.count - a.count || a.platform.localeCompare(b.platform));
}
