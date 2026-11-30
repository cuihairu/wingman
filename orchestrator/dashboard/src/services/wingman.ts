/**
 * @name Wingman API Service
 * @description Connects to the Wingman backend server
 *
 * The per-domain implementations live in ./wingman/
 * (types/agents/batch/teams/workflows/scripts/format); this file is a
 * compatibility facade whose named and default export aggregations keep the
 * existing import paths unchanged.
 */

import { getAgents, shutdownAgent } from './wingman/agents';
import { batchRunScript, batchStopScript, batchCreateTrigger } from './wingman/batch';
import { getTeams, getTeam, pushTeamMessage } from './wingman/teams';
import { getWorkflows, getWorkflow, submitWorkflow, cancelWorkflow } from './wingman/workflows';
import {
  getScripts,
  getScriptContent,
  saveScriptContent,
  createScript,
  deleteScript,
  runScript,
  stopScript,
  getScriptLogs,
} from './wingman/scripts';
import {
  formatBytes,
  formatDuration,
  getAgentStatusColor,
  getWorkflowStatusColor,
  getStepStatusColor,
} from './wingman/format';

export * from './wingman/types';
export * from './wingman/agents';
export * from './wingman/batch';
export * from './wingman/teams';
export * from './wingman/workflows';
export * from './wingman/scripts';
export * from './wingman/format';

export default {
  // Agent
  getAgents,
  shutdownAgent,
  // Team
  getTeams,
  getTeam,
  pushTeamMessage,
  // Workflow
  getWorkflows,
  getWorkflow,
  submitWorkflow,
  cancelWorkflow,
  // Script
  getScripts,
  getScriptContent,
  saveScriptContent,
  createScript,
  deleteScript,
  runScript,
  stopScript,
  getScriptLogs,
  // Batch
  batchRunScript,
  batchStopScript,
  batchCreateTrigger,
  // Utils
  formatBytes,
  formatDuration,
  getAgentStatusColor,
  getWorkflowStatusColor,
  getStepStatusColor,
};
