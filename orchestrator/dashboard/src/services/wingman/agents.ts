import { request } from '@umijs/max';
import {
  ApiResponse,
  AgentInfo,
  AgentTrigger,
  asArray,
  asRecord,
  normalizeApiResponse,
  toNumber,
  toStrictNumber,
  stringList,
} from './types';

// ========== API endpoints ==========

// Agent management
export async function getAgents() {
  return request<ApiResponse<AgentInfo[]>>('/api/agents', {
    method: 'GET',
  });
}

export async function shutdownAgent(agentId: string) {
  return request<ApiResponse<void>>(`/api/agents/${agentId}/shutdown`, {
    method: 'POST',
  });
}

// setAgentTags sets agent tags (grouping); requires admin
export async function setAgentTags(agentId: string, tags: string[]) {
  return request<ApiResponse<void>>(`/api/agents/${agentId}/tags`, {
    method: 'PUT',
    data: { tags },
  });
}

// ========== Executions (ADR: Execution as the Platform Core Object) ==========

// ExecutionStatus state machine: pending→queued→running→five terminal branches
export type ExecutionStatus =
  | 'pending'
  | 'queued'
  | 'running'
  | 'succeeded'
  | 'failed'
  | 'cancelled'
  | 'timeout'
  | 'lost';

// ExecutionView server-side Execution view (/api/executions output; Result/Artifacts already expanded)
export interface ExecutionView {
  id: number;
  executionId: string;
  /** 0 = dispatched directly (run_script/batch), not a workflow step */
  workflowId: number;
  stepId: string;
  agentId: string;
  scriptPath: string;
  status: ExecutionStatus;
  startedAt: string;
  finishedAt: string;
  timeoutSec: number;
  result?: unknown;
  artifacts: string[];
  createdAt: string;
}

// ExecutionListQuery list query params (pagination + filters)
export interface ExecutionListQuery {
  page?: number;
  pageSize?: number;
  status?: string;
  agentId?: string;
}

// ExecutionListResult paginated result
export interface ExecutionListResult {
  data: ExecutionView[];
  total: number;
  page: number;
  pageSize: number;
}

// listExecutions execution record list (any logged-in user)
export async function listExecutions(params: ExecutionListQuery) {
  const search = new URLSearchParams();
  if (params.page) search.set('page', String(params.page));
  if (params.pageSize) search.set('pageSize', String(params.pageSize));
  if (params.status) search.set('status', params.status);
  if (params.agentId) search.set('agentId', params.agentId);
  const qs = search.toString();
  return request<{ success: boolean } & ExecutionListResult>(
    `/api/executions${qs ? `?${qs}` : ''}`,
    {
      method: 'GET',
    },
  );
}

// getExecution execution record detail
export async function getExecution(id: number) {
  return request<ApiResponse<ExecutionView>>(`/api/executions/${id}`, {
    method: 'GET',
  });
}

// getExecutionStatusColor status semantic color (consistent with the Agent/Workflow status color conventions)
export function getExecutionStatusColor(status: ExecutionStatus): string {
  switch (status) {
    case 'succeeded':
      return 'green';
    case 'failed':
      return 'red';
    case 'running':
      return 'processing';
    case 'timeout':
      return 'orange';
    case 'cancelled':
      return 'default';
    case 'lost':
      return 'volcano';
    default:
      return 'blue'; // pending / queued
  }
}

// normalizeAgentTrigger normalizes runtime trigger.list entries:
// missing fields/type mismatches fall back to safe defaults so the
// rendering layer never throws.
export function normalizeAgentTrigger(value: unknown): AgentTrigger {
  const item = asRecord(value);
  const condition = asRecord(item.condition);
  const region = asRecord(condition.region);
  return {
    id: String(item.id ?? ''),
    name: String(item.name ?? item.id ?? '未命名触发器'), // i18n-keep: asserted in tests/wingman.test.ts, user-visible fallback name
    enabled: item.enabled === true,
    type: String(item.type ?? condition.type ?? ''),
    condition: {
      type: String(condition.type ?? item.type ?? ''),
      value: String(condition.value ?? ''),
      region: {
        x: toStrictNumber(region.x),
        y: toStrictNumber(region.y),
        width: toStrictNumber(region.width),
        height: toStrictNumber(region.height),
      },
      tolerance: toStrictNumber(condition.tolerance),
      interval: toStrictNumber(condition.interval),
      enabled: condition.enabled !== false,
    },
    actions: asArray<Record<string, unknown>>(item.actions).map((action) => {
      const record = asRecord(action);
      return {
        type: String(record.type ?? ''),
        value: String(record.value ?? ''),
        x: toStrictNumber(record.x),
        y: toStrictNumber(record.y),
        delay: toStrictNumber(record.delay),
      };
    }),
    oneShot: item.oneShot === true,
    cooldown: toStrictNumber(item.cooldown),
    lastTriggered: item.lastTriggered === true,
  };
}

// getAgentTriggers lists the triggers of one agent (relayed via the Go server to runtime trigger.list)
export async function getAgentTriggers(agentId: string) {
  const response = await request<ApiResponse<unknown[]>>(`/api/agents/${agentId}/triggers`, {
    method: 'GET',
  });
  return normalizeApiResponse(response, (data) => asArray(data).map(normalizeAgentTrigger));
}

// toggleAgentTrigger toggles a trigger's enabled state (requires agents:manage)
export async function toggleAgentTrigger(agentId: string, triggerId: string) {
  return request<ApiResponse<{ id: string; enabled: boolean }>>(
    `/api/agents/${agentId}/triggers/toggle`,
    {
      method: 'POST',
      data: { id: triggerId },
    },
  );
}

// AgentTriggerConfigInput trigger config input (editable subset of runtime TriggerConfig)
export interface AgentTriggerConfigInput {
  name: string;
  enabled?: boolean;
  oneShot?: boolean;
  cooldown?: number;
  condition?: {
    type?: string;
    value?: string;
    tolerance?: number;
    interval?: number;
    enabled?: boolean;
    region?: { x: number; y: number; width: number; height: number };
  };
  actions?: Array<{
    type?: string;
    value?: string;
    x?: number;
    y?: number;
    delay?: number;
  }>;
}

// createAgentTrigger creates a trigger on the given agent (requires agents:manage)
export async function createAgentTrigger(agentId: string, config: AgentTriggerConfigInput) {
  return request<ApiResponse<{ id: string; name: string }>>(`/api/agents/${agentId}/triggers`, {
    method: 'POST',
    data: config,
  });
}

// updateAgentTrigger updates trigger config (partial fields; requires agents:manage)
export async function updateAgentTrigger(
  agentId: string,
  triggerId: string,
  config: AgentTriggerConfigInput,
) {
  return request<ApiResponse<{ id: string }>>(`/api/agents/${agentId}/triggers/${triggerId}`, {
    method: 'PUT',
    data: config,
  });
}

// removeAgentTrigger deletes a trigger (requires agents:manage)
export async function removeAgentTrigger(agentId: string, triggerId: string) {
  return request<ApiResponse<{ id: string }>>(`/api/agents/${agentId}/triggers/${triggerId}`, {
    method: 'DELETE',
  });
}
