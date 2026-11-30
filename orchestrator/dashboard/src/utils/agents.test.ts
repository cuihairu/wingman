/**
 * Agent-view pure function tests: tag grouping + platform counts.
 * View-layer JSX is outside coverage (no test imports pages/), so grouping and counting edge cases
 * can only be pinned down here.
 */
import type { AgentInfo } from '@/services/wingman';
import { countByPlatform, groupAgentsByTag } from './agents';

// Minimal usable AgentInfo: grouping/counting only read tags and platform; other fields are placeholders
const agent = (agentId: string, tags?: string[], platform?: string): AgentInfo =>
  ({
    agentId,
    hostname: agentId,
    ip: '0.0.0.0',
    status: 'online',
    currentTask: '',
    resources: {},
    lastSeen: 0,
    tags,
    platform,
  }) as unknown as AgentInfo;

describe('groupAgentsByTag', () => {
  it('multi-tag agents belong to several groups; group names sorted, input order preserved within groups', () => {
    const agents = [agent('a', ['prod', 'us']), agent('b', ['us']), agent('c', ['prod'])];
    const groups = groupAgentsByTag(agents);
    expect(groups.map((g) => g.tag)).toEqual(['prod', 'us']);
    expect(groups[0].agents.map((a) => a.agentId)).toEqual(['a', 'c']);
    expect(groups[1].agents.map((a) => a.agentId)).toEqual(['a', 'b']);
  });

  it('untagged agents go into the ungrouped bucket at the end; missing tags count as ungrouped', () => {
    const agents = [agent('a', ['staging']), agent('b'), agent('c', [])];
    const groups = groupAgentsByTag(agents);
    expect(groups.map((g) => g.tag)).toEqual(['staging', null]);
    expect(groups[1].agents.map((a) => a.agentId)).toEqual(['b', 'c']);
  });

  it('an empty list yields no groups; the ungrouped bucket is omitted', () => {
    expect(groupAgentsByTag([])).toEqual([]);
    expect(groupAgentsByTag([agent('a', ['only'])]).map((g) => g.tag)).toEqual(['only']);
  });
});

describe('countByPlatform', () => {
  it('counts by platform, treating a missing platform as desktop', () => {
    const agents = [
      agent('a', undefined, 'android'),
      agent('b', undefined, 'android'),
      agent('c', undefined, 'desktop'),
      agent('d'),
    ];
    expect(countByPlatform(agents)).toEqual([
      { platform: 'android', count: 2 },
      { platform: 'desktop', count: 2 },
    ]);
  });

  it('sorts equal counts by platform name; an empty list returns an empty array', () => {
    expect(countByPlatform([])).toEqual([]);
    expect(
      countByPlatform([agent('a', undefined, 'ios'), agent('b', undefined, 'desktop')]),
    ).toEqual([
      { platform: 'desktop', count: 1 },
      { platform: 'ios', count: 1 },
    ]);
  });
});
