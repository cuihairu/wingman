/**
 * The RTL async wait window (waitFor/findBy's asyncUtilTimeout) is scaled
 * proportionally to the degree of CPU oversubscription. Single source of
 * truth: the global configure in tests/setupRTL.jsx, jest.config.ts's
 * testTimeout, and explicit waitFor timeouts in individual test files all
 * take their values from here.
 *
 * Background: fixed wall-clock windows (RTL's default 1s, the earlier fixed
 * 5s) are calibrated for a "dedicated machine". On a shared machine, the full
 * jest run (13 workers) plus external load can push a 14-core box to 6-7x
 * oversubscription, when any dedicated-calibrated window produces false reds
 * ("assertion condition correct, just slow machine") (measured at load ~89:
 * full run across 4 suites, 11 cases false red; the same load run serially
 * with --runInBand was 8/8 green — pure timing, not a logic regression).
 *
 * Formula: window = 5s baseline x oversubscription factor (1-minute loadavg
 * / core count, rounded up, floor 1), capped at 60s. Idle machines and CI
 * runners have factor 1, exactly matching the fixed 5s behavior; only truly
 * oversubscribed machines get a larger window, and what grows is only the
 * upper bound for "waiting on a condition" — it returns as soon as the
 * condition is met, adding zero cost to the green path.
 */
import os from 'os';

const BASE_WINDOW_MS = 5000;
const CAP_MS = 60000;

function cpuStarvationFactor(): number {
  const cores = Math.max(1, os.cpus().length);
  return Math.max(1, Math.ceil(os.loadavg()[0] / cores));
}

export const RTL_ASYNC_UTIL_TIMEOUT = Math.min(BASE_WINDOW_MS * cpuStarvationFactor(), CAP_MS);
