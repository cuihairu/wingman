/**
 * Shared remote desktop test helpers (split out of the module-level helper
 * section of index.test.tsx): fake ticket client / last Client handle / fake
 * InputStream / shared params and relaxed waitFor. The
 * require('guacamole-common-js') relies on the jest.mock hoisted at the top
 * of each test file (ES imports are hoisted above jest.mock by babel-jest,
 * so semantics are unchanged from before the split).
 */
import { waitFor } from '@testing-library/react';
import { RTL_ASYNC_UTIL_TIMEOUT } from '@/testSupport/rtlWindow';
import type { RemoteSessionParams, TicketClient } from './index';

const G = require('guacamole-common-js');
const MockedClient = G.Client as jest.Mock;

/** Stable fake ticket client (a new object per render would make the hook rebuild the session) */
function fakeTicketClient(overrides: Partial<TicketClient> = {}): TicketClient {
  return {
    issueTicket: jest.fn().mockResolvedValue({ ticket: 'tk-1', expiresAt: '2026-01-01T00:00:00Z' }),
    tunnelURL: jest.fn(() => 'ws://host/tunnel?tk-1'),
    ...overrides,
  };
}

function lastClient() {
  return MockedClient.mock.results[MockedClient.mock.results.length - 1].value;
}

/** Fake InputStream: captures registered onblob/onend handlers for feeding chunks */
function fakeInputStream() {
  let blobHandler: (data: string) => void = () => {};
  let endHandler: () => void = () => {};
  const stream = {
    sendAck: jest.fn(),
    set onblob(fn: (d: string) => void) {
      blobHandler = fn;
    },
    get onblob() {
      return blobHandler;
    },
    set onend(fn: () => void) {
      endHandler = fn;
    },
    get onend() {
      return endHandler;
    },
  };
  // Forward through the closure (don't snapshot blobHandler/endHandler: the
  // component replaces the references inside the setters)
  return {
    stream,
    emitBlob: (d: string) => blobHandler(d),
    emitEnd: () => endHandler(),
  };
}

const BASE_PARAMS: RemoteSessionParams = { agentId: 'agent-1', protocol: 'rdp' };

/**
 * Relaxed waitFor: jest/RTL's default 1000ms timeout occasionally yields a
 * false failure on the "issue ticket → create client → setState" async chain
 * when the CPU is saturated (CI running the whole repo in parallel). The
 * window uses the shared adaptive value (scales up with CPU oversubscription,
 * 5s when idle; see @/testSupport/rtlWindow). Only the **wait window** is
 * relaxed — no assertion is weakened.
 */
const WAIT_TIMEOUT = RTL_ASYNC_UTIL_TIMEOUT;
const waitForUI: typeof waitFor = (callback, options) =>
  waitFor(callback, { timeout: WAIT_TIMEOUT, ...options });

/**
 * Stable ticket client shared by the probe components.
 *
 * The hook puts ticketClient in the effect deps: creating a new object inside
 * the render body would rebuild the session on every re-render (tickets are
 * single-use → repeated issuing plus pixel-surface interruptions), trapping
 * tests in a loop. So create one in beforeEach per test and only reference it
 * in the component.
 */

export { fakeTicketClient, lastClient, fakeInputStream, BASE_PARAMS, WAIT_TIMEOUT, waitForUI };
