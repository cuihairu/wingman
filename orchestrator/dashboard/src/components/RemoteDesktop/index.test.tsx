/**
 * Remote desktop shared-module tests (design §7 item 3 extraction boundary) -- barrel
 * contract and pure helpers:
 *   - base64 helpers (UTF-8-safe round trips, binary path)
 *   - protocol capability derivation (SSH/RDP have a file channel, VNC does not)
 *   - barrel completeness (index.ts contract surface used by cockpit)
 *   - createWingmanTicketClient (ticket/tunnel path forwarding)
 * Connection lifecycle, toolbar, error degradation, and main panel are covered by the
 * other *.test.tsx files in this directory.
 *
 * guacamole-common-js is fully mocked (jsdom has no real WS).
 */
import {
  createWingmanTicketClient,
  guacDecodeBase64,
  guacDecodeBase64ToBytes,
  guacEncodeBase64,
  protocolCapabilities,
  REMOTE_PROTOCOL_LABEL,
  type RemoteSessionParams,
} from './index';
import { createRemoteTicket, guacamoleWSPath } from '@/services/remote';

jest.mock('@/services/remote', () => ({
  createRemoteTicket: jest.fn(),
  guacamoleWSPath: jest.fn(() => 'ws://host/api/remote/guacamole'),
}));

jest.mock('guacamole-common-js', () => {
  const m = require('./index.testMocks');
  return { __esModule: true, default: m.mocks, ...m.mocks };
});

beforeEach(() => {
  jest.clearAllMocks();
});

// ---------- base64 ----------

describe('base64 helpers', () => {
  it('round-trips non-ASCII text and emoji losslessly and matches standard base64', () => {
    const text = 'Clipboard ✓ 🚀 clipboard';
    expect(guacDecodeBase64(guacEncodeBase64(text))).toBe(text);
    expect(guacEncodeBase64('abc')).toBe(btoa('abc'));
    // Empty-string edge case
    expect(guacEncodeBase64('')).toBe('');
    expect(guacDecodeBase64('')).toBe('');
  });

  it('guacDecodeBase64ToBytes produces bytes usable as a BlobPart', () => {
    const bytes = guacDecodeBase64ToBytes(btoa('AB'));
    expect(bytes).toBeInstanceOf(Uint8Array);
    expect(Array.from(bytes)).toEqual([65, 66]);
    // Can be fed directly to Blob (binary path without text conversion)
    expect(new Blob([bytes]).size).toBe(2);
    expect(guacDecodeBase64ToBytes('').length).toBe(0);
  });
});

// ---------- Protocol capabilities ----------

describe('protocolCapabilities', () => {
  it('ssh uses SFTP and rdp uses drive redirection; both have a file channel', () => {
    expect(protocolCapabilities('ssh')).toEqual({
      fileTransfer: true,
      fileTransferHint: '经 SFTP 传到远端家目录', // i18n-keep: hint from src/components/RemoteDesktop/types.ts
    });
    expect(protocolCapabilities('rdp').fileTransfer).toBe(true);
    expect(protocolCapabilities('rdp').fileTransferHint).toContain('驱动器重定向'); // i18n-keep: hint from src/components/RemoteDesktop/types.ts
  });

  it('vnc has no file channel (none at the RFB protocol layer) and no hint text', () => {
    expect(protocolCapabilities('vnc')).toEqual({ fileTransfer: false, fileTransferHint: '' });
  });

  it('provides display names for all three protocols', () => {
    expect(REMOTE_PROTOCOL_LABEL).toEqual({ rdp: 'RDP', vnc: 'VNC', ssh: 'SSH' });
  });
});

// ---------- Barrel completeness (contract surface per design §7 item 3) ----------

describe('barrel exports (index.ts)', () => {
  it('exposes the four boundary pieces, report modal, and helpers (cockpit plugs in here)', async () => {
    const barrel = await import('./index');
    // Four extracted boundary pieces
    expect(typeof barrel.useGuacamoleSession).toBe('function');
    expect(typeof barrel.RemoteErrorNotice).toBe('function');
    expect(typeof barrel.classifyRemoteError).toBe('function');
    expect(typeof barrel.RemoteDesktopToolbar).toBe('function');
    // Ticket client
    expect(typeof barrel.createWingmanTicketClient).toBe('function');
    // Composite component and report
    expect(typeof barrel.RemoteDesktopPanel).toBe('function');
    expect(typeof barrel.RemoteSessionReportModal).toBe('function');
    // base64 helpers
    expect(typeof barrel.guacEncodeBase64).toBe('function');
    expect(typeof barrel.guacDecodeBase64).toBe('function');
    expect(typeof barrel.guacDecodeBase64ToBytes).toBe('function');
    // Types and constants
    expect(typeof barrel.protocolCapabilities).toBe('function');
    expect(barrel.REMOTE_PROTOCOL_LABEL).toBeDefined();
  });
});

// ---------- Ticket client ----------

describe('createWingmanTicketClient', () => {
  it('forwards wingman /api/remote ticket and WS paths', async () => {
    (createRemoteTicket as jest.Mock).mockResolvedValue({ ticket: 'tk-9', expiresAt: 'x' });
    const client = createWingmanTicketClient();
    const params: RemoteSessionParams = { agentId: 'a', protocol: 'ssh', readOnly: true };
    await expect(client.issueTicket(params)).resolves.toEqual({ ticket: 'tk-9', expiresAt: 'x' });
    expect(createRemoteTicket).toHaveBeenCalledWith(params);
    expect(client.tunnelURL('tk-9')).toBe('ws://host/api/remote/guacamole');
    expect(guacamoleWSPath).toHaveBeenCalledWith();
  });
});
