import { request } from '@umijs/max';
import {
  ApiResponse,
  RawRecord,
  asArray,
  asRecord,
  normalizeApiResponse,
  toNumber,
  toStrictNumber,
  stringList,
} from './types';
import { AgentTriggerConfigInput } from './agents';

// ========== Batch operations (POST /api/agents/batch/*) ==========

// BatchAgentSelector batch target selector: either agentIds or tags may be
// non-empty; providing both takes the union
export interface BatchAgentSelector {
  agentIds?: string[];
  tags?: string[];
}

// BatchAgentResult batch operation result for a single agent
export interface BatchAgentResult {
  agentId: string;
  success: boolean;
  error?: string;
}

// BatchSummary batch operation summary (partial failures are not an overall
// failure; each agent is marked individually)
export interface BatchSummary {
  total: number;
  succeeded: number;
  failed: number;
  results: BatchAgentResult[];
}

// normalizeBatchSummary lenient normalization of the batch summary (falls
// back to safe values on missing fields/type mismatch)
export function normalizeBatchSummary(value: unknown): BatchSummary {
  const item = asRecord(value);
  return {
    total: toNumber(item.total),
    succeeded: toNumber(item.succeeded),
    failed: toNumber(item.failed),
    results: asArray<Record<string, unknown>>(item.results).map((raw) => {
      const result = asRecord(raw);
      return {
        agentId: String(result.agentId ?? ''),
        success: result.success === true,
        error: result.error ? String(result.error) : undefined,
      };
    }),
  };
}

async function requestBatch(selector: BatchAgentSelector, url: string, data: RawRecord) {
  const response = await request<ApiResponse<unknown>>(url, {
    method: 'POST',
    data: { ...selector, ...data },
  });
  return normalizeApiResponse(response, (raw) => normalizeBatchSummary(raw));
}

// batchRunScript run a script in batch (requires scripts:run; an invalid
// path gets a server-side 400 and nothing is dispatched)
export async function batchRunScript(selector: BatchAgentSelector, path: string) {
  return requestBatch(selector, '/api/agents/batch/run-script', { path });
}

// batchStopScript stop a script in batch (requires scripts:run; executionId is the script name)
export async function batchStopScript(selector: BatchAgentSelector, executionId: string) {
  return requestBatch(selector, '/api/agents/batch/stop-script', { executionId });
}

// batchCreateTrigger dispatch triggers in batch (requires agents:manage; config identical to the single-agent endpoint)
export async function batchCreateTrigger(
  selector: BatchAgentSelector,
  config: AgentTriggerConfigInput,
) {
  return requestBatch(selector, '/api/agents/batch/trigger', { ...config });
}
