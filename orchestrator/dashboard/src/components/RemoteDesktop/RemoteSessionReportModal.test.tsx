/**
 * Session audit report panel and service tests (design §11 P1 "audit report presentation").
 *
 * Panel: queries on open (last week by default), renders four views from one source, resets to page 1
 * on dimension/bucket/mode changes, plus pagination, empty and error states.
 * Service: parameter assembly (omit empty values), missing-field fallbacks, and error propagation.
 */
import { fireEvent, render, screen, waitFor } from '@testing-library/react';
import React from 'react';
import RemoteSessionReportModal from './RemoteSessionReportModal';
import {
  listRemoteSessions,
  type RemoteSessionEntry,
  type RemoteSessionReport,
} from '@/services/remote';

jest.mock('@/services/remote', () => ({
  listRemoteSessions: jest.fn(),
}));

const mockedList = listRemoteSessions as jest.MockedFunction<typeof listRemoteSessions>;

// waitFor is configured globally by setupRTL (adaptive to CPU oversubscription, see
// @/testSupport/rtlWindow); no local declaration here

/** Build a complete report response */
function makeReport(overrides: Partial<RemoteSessionReport> = {}): RemoteSessionReport {
  return {
    data: [
      {
        id: 1,
        sessionId: 'sess-1',
        agentId: 'agent-a',
        operator: 'alice',
        protocol: 'rdp',
        host: '10.0.0.5',
        port: 3389,
        readOnly: false,
        record: true,
        recordingName: 'agent-a-sess-1.mjs',
        status: 'closed',
        startedAt: '2026-09-25T10:00:00Z',
        endedAt: '2026-09-25T10:05:00Z',
        durationMs: 300000,
      },
      {
        id: 2,
        sessionId: 'sess-2',
        agentId: 'agent-b',
        operator: 'bob',
        protocol: 'vnc',
        host: '10.0.0.6',
        port: 5901,
        readOnly: true,
        record: false,
        status: 'failed',
        failReason: 'guacd unreachable',
        startedAt: '2026-09-25T11:00:00Z',
        durationMs: 0,
      },
    ],
    total: 2,
    page: 1,
    size: 10,
    summary: {
      total: 12,
      closed: 10,
      failed: 2,
      recorded: 4,
      control: 5,
      viewOnly: 7,
      totalMsSum: 3_600_000,
    },
    groups: [
      { key: 'rdp', count: 8, msSum: 3_000_000, failed: 1 },
      { key: 'vnc', count: 4, msSum: 600_000, failed: 1 },
    ],
    buckets: [{ bucket: '2026-09-25T00:00:00Z', count: 12, failed: 2, msSum: 3_600_000 }],
    ...overrides,
  };
}

beforeEach(() => {
  jest.clearAllMocks();
  mockedList.mockResolvedValue(makeReport());
});

function renderModal(props: Partial<React.ComponentProps<typeof RemoteSessionReportModal>> = {}) {
  const onCancel = jest.fn();
  const utils = render(<RemoteSessionReportModal open onCancel={onCancel} {...props} />);
  return { ...utils, onCancel };
}

describe('RemoteSessionReportModal', () => {
  it('queries on open: last week by default with default grouping/bucket', async () => {
    renderModal();
    await waitFor(() => expect(mockedList).toHaveBeenCalled());
    const arg = mockedList.mock.calls[0][0] ?? {};
    expect(arg).toMatchObject({ page: 1, size: 10, groupBy: 'protocol', bucket: 'day' });
    // Default window 168h: timestamp one week ago (loose bounds to avoid clock jitter)
    const since = Date.parse(String(arg.start));
    const deltaHours = (Date.now() - since) / 3600_000;
    expect(deltaHours).toBeGreaterThan(167);
    expect(deltaHours).toBeLessThan(169);
  });

  it('does not query while closed (controlled toggle)', () => {
    render(<RemoteSessionReportModal open={false} onCancel={jest.fn()} />);
    expect(mockedList).not.toHaveBeenCalled();
  });

  it('renders six summary tiles + two list rows + group distribution + time trend', async () => {
    renderModal();
    await waitFor(() => expect(screen.getByText('alice')).toBeTruthy());

    // Summary: total sessions / normal close / failed connect / control / view-only / total duration
    expect(screen.getByText('会话总数')).toBeTruthy(); // i18n-keep: statistic from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('12')).toBeTruthy();
    // The closed-status label appears as both a summary title and a status tag → getAllByText // i18n-keep
    expect(screen.getAllByText('正常断开').length).toBeGreaterThanOrEqual(2); // i18n-keep: statistic/tag from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('10')).toBeTruthy();
    expect(screen.getAllByText('建连失败').length).toBeGreaterThanOrEqual(2); // i18n-keep: statistic/tag from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('接管次数')).toBeTruthy(); // i18n-keep: statistic from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('5')).toBeTruthy();
    expect(screen.getByText('监看次数')).toBeTruthy(); // i18n-keep: statistic from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('7')).toBeTruthy();
    // Total duration formatting: 3,600,000ms = 1h 0m
    expect(screen.getByText('累计时长')).toBeTruthy(); // i18n-keep: statistic from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('1时0分')).toBeTruthy(); // i18n-keep: formatted duration from src/components/RemoteDesktop/RemoteSessionReportModal.tsx

    // List: protocol / mode / status / recording
    // "RDP/VNC" appears in both the table and group distribution → getAllByText
    expect(screen.getAllByText('RDP').length).toBeGreaterThanOrEqual(1);
    expect(screen.getAllByText('VNC').length).toBeGreaterThanOrEqual(1);
    expect(screen.getByText('接管')).toBeTruthy(); // i18n-keep: mode tag from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('监看')).toBeTruthy(); // i18n-keep: mode tag from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    // Duration: 5m / 0ms (zero shows as 0ms to distinguish "instant" from "no duration")
    expect(screen.getByText('5分0秒')).toBeTruthy(); // i18n-keep: formatted duration from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('0ms')).toBeTruthy(); // i18n-keep: zero duration from src/components/RemoteDesktop/RemoteSessionReportModal.tsx

    // Group distribution + time trend
    expect(screen.getByText('维度分布（按协议）')).toBeTruthy(); // i18n-keep: card title from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('8 次 · 50分0秒 · 失败 1')).toBeTruthy(); // i18n-keep: aggregation from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('时间趋势（按天）')).toBeTruthy(); // i18n-keep: card title from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('12 次 · 1时0分 · 失败 2')).toBeTruthy(); // i18n-keep: aggregation from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
  });

  it('changing grouping/bucket/mode returns to page 1 and re-queries', async () => {
    renderModal();
    await waitFor(() => expect(mockedList).toHaveBeenCalledTimes(1));

    // Grouping: by operator
    fireEvent.mouseDown(document.querySelectorAll('.ant-select-selector')[0]);
    fireEvent.click(await screen.findByTitle('按操作者')); // i18n-keep: select option from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    await waitFor(() => expect(mockedList).toHaveBeenCalledTimes(2));
    expect(mockedList.mock.calls[1][0]).toMatchObject({ groupBy: 'operator', page: 1 });
    expect(screen.getByText('维度分布（按操作者）')).toBeTruthy(); // i18n-keep: card title from src/components/RemoteDesktop/RemoteSessionReportModal.tsx

    // Bucket: by month
    fireEvent.mouseDown(document.querySelectorAll('.ant-select-selector')[1]);
    fireEvent.click(await screen.findByTitle('按月')); // i18n-keep: select option from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    await waitFor(() => expect(mockedList).toHaveBeenCalledTimes(3));
    expect(mockedList.mock.calls[2][0]).toMatchObject({ bucket: 'month', page: 1 });
    expect(screen.getByText('时间趋势（按月）')).toBeTruthy(); // i18n-keep: card title from src/components/RemoteDesktop/RemoteSessionReportModal.tsx

    // Mode: control only
    fireEvent.mouseDown(document.querySelectorAll('.ant-select-selector')[2]);
    fireEvent.click(await screen.findByTitle('仅接管')); // i18n-keep: select option from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    await waitFor(() => expect(mockedList).toHaveBeenCalledTimes(4));
    expect(mockedList.mock.calls[3][0]).toMatchObject({ mode: 'control', page: 1 });
  });

  it('selecting the combined view/control mode clears the filter', async () => {
    renderModal();
    await waitFor(() => expect(mockedList).toHaveBeenCalledTimes(1));
    fireEvent.mouseDown(document.querySelectorAll('.ant-select-selector')[2]);
    fireEvent.click(await screen.findByTitle('仅监看')); // i18n-keep: select option from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    await waitFor(() => expect(mockedList).toHaveBeenCalledTimes(2));
    expect(mockedList.mock.calls[1][0]?.mode).toBe('view');

    fireEvent.mouseDown(document.querySelectorAll('.ant-select-selector')[2]);
    fireEvent.click(await screen.findByTitle('监看+接管')); // i18n-keep: select option from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    await waitFor(() => expect(mockedList).toHaveBeenCalledTimes(3));
    expect(mockedList.mock.calls[2][0]?.mode).toBeUndefined();
  });

  it('pagination re-queries with the target page number', async () => {
    mockedList.mockResolvedValue(makeReport({ total: 30, page: 1, size: 10 }));
    renderModal();
    await waitFor(() => expect(mockedList).toHaveBeenCalledTimes(1));

    fireEvent.click(screen.getByTitle('2'));
    await waitFor(() => expect(mockedList).toHaveBeenCalledTimes(2));
    expect(mockedList.mock.calls[1][0]).toMatchObject({ page: 2 });
  });

  it('refresh re-queries the current page silently (no loading flash)', async () => {
    renderModal();
    await waitFor(() => expect(mockedList).toHaveBeenCalledTimes(1));
    await waitFor(() => expect(screen.queryByText(/会话总数/)).toBeTruthy()); // i18n-keep: statistic from src/components/RemoteDesktop/RemoteSessionReportModal.tsx

    // Pending response: the table must not enter a loading state on the silent path
    let release: (v: RemoteSessionReport) => void = () => {};
    mockedList.mockImplementationOnce(
      () =>
        new Promise<RemoteSessionReport>((resolve) => {
          release = resolve;
        }),
    );
    fireEvent.click(screen.getByText(/^刷\s?新$/)); // i18n-keep: refresh button from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    await waitFor(() => expect(mockedList).toHaveBeenCalledTimes(2));
    // Old data remains, no loading overlay → silent path works
    expect(screen.queryByText(/会话总数/)).toBeTruthy(); // i18n-keep: statistic from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(document.querySelector('.ant-table-loading')).toBeNull();

    release(makeReport());
    await waitFor(() => expect(document.querySelector('.ant-table-loading')).toBeNull());
  });

  it('empty state: list and both aggregations show their empty messages', async () => {
    mockedList.mockResolvedValue({
      data: [],
      total: 0,
      page: 1,
      size: 10,
      summary: {
        total: 0,
        closed: 0,
        failed: 0,
        recorded: 0,
        control: 0,
        viewOnly: 0,
        totalMsSum: 0,
      },
      groups: [],
      buckets: [],
    });
    renderModal();
    await waitFor(() => expect(screen.getAllByText('该区间无会话').length).toBe(2)); // i18n-keep: empty state from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('该区间无会话记录')).toBeTruthy(); // i18n-keep: empty state from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
  });

  it('query failure shows an error banner without stale data', async () => {
    mockedList.mockRejectedValue(new Error('desktop:view permission required'));
    renderModal();
    await waitFor(() => expect(screen.getByText('会话审计报表不可用')).toBeTruthy()); // i18n-keep: alert from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('desktop:view permission required')).toBeTruthy();
    // Error state renders neither table nor summary (avoid presenting stale results as current)
    expect(screen.queryByText('会话总数')).toBeNull(); // i18n-keep: statistic from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
  });

  it('non-Error rejection uses the fallback message', async () => {
    mockedList.mockRejectedValue('boom');
    renderModal();
    await waitFor(() => expect(screen.getByText('获取会话审计报表失败')).toBeTruthy()); // i18n-keep: fallback error from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
  });

  it('close button forwards onCancel', async () => {
    const { onCancel } = renderModal();
    await waitFor(() => expect(mockedList).toHaveBeenCalled());
    // antd inserts a space into the two-character Chinese close-button label // i18n-keep
    fireEvent.click(screen.getByText(/^关\s?闭$/)); // i18n-keep: close button from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(onCancel).toHaveBeenCalled();
  });

  it('renders the read-only disclosure: no credentials or screen content', async () => {
    renderModal();
    await waitFor(() => expect(screen.getByText(/不含任何凭证与画面内容/)).toBeTruthy()); // i18n-keep: footer note from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
  });

  it('duration formatting: seconds / no failure suffix / unknown protocol keys shown verbatim', async () => {
    mockedList.mockResolvedValue(
      makeReport({
        data: [
          {
            id: 1,
            sessionId: 'quick',
            agentId: 'agent-a',
            operator: 'alice',
            protocol: 'rdp',
            host: '10.0.0.5',
            port: 3389,
            readOnly: true,
            record: false,
            status: 'closed',
            startedAt: '2026-09-25T10:00:00Z',
            durationMs: 45000, // 45 seconds → seconds branch
          },
        ],
        total: 1,
        // Zero failures → no "failed N" suffix; grouping includes a key unknown to the backend
        groups: [
          { key: 'rdp', count: 3, msSum: 45000, failed: 0 },
          { key: 'gnx', count: 1, msSum: 0, failed: 0 },
        ],
        buckets: [{ bucket: '2026-09-25T00:00:00Z', count: 4, failed: 0, msSum: 45000 }],
      }),
    );
    renderModal();
    await waitFor(() => expect(screen.getByText('45秒')).toBeTruthy()); // i18n-keep: formatted duration from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    // No suffix when there are zero failures
    expect(screen.getByText('3 次 · 45秒')).toBeTruthy(); // i18n-keep: aggregation from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('4 次 · 45秒')).toBeTruthy(); // i18n-keep: aggregation from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    // Unknown protocol key is shown verbatim under protocol grouping (not "undefined")
    expect(screen.getByText('gnx')).toBeTruthy();
    // Rows without a recording show "-" instead of a Tag
    expect(screen.getAllByText('-').length).toBeGreaterThan(0);
    expect(screen.queryByText('有')).toBeNull(); // i18n-keep: recording tag from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
  });

  it('group-key display: friendly name for protocol, verbatim for other groupings', async () => {
    // With groupBy=protocol, 'alice-ops' is not a protocol → show verbatim (no false mapping)
    mockedList.mockResolvedValue(
      makeReport({ groups: [{ key: 'alice-ops', count: 2, msSum: 2000, failed: 1 }] }),
    );
    renderModal();
    await waitFor(() => expect(screen.getByText('维度分布（按协议）')).toBeTruthy()); // i18n-keep: card title from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('alice-ops')).toBeTruthy();
    expect(screen.getByText('2 次 · 2秒 · 失败 1')).toBeTruthy(); // i18n-keep: aggregation from src/components/RemoteDesktop/RemoteSessionReportModal.tsx

    // Switch to "by operator": key shown verbatim
    fireEvent.mouseDown(document.querySelectorAll('.ant-select-selector')[0]);
    fireEvent.click(await screen.findByTitle('按操作者')); // i18n-keep: select option from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    await waitFor(() => expect(screen.getByText('维度分布（按操作者）')).toBeTruthy()); // i18n-keep: card title from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    expect(screen.getByText('alice-ops')).toBeTruthy();

    // Switch to "by agent" grouping
    fireEvent.mouseDown(document.querySelectorAll('.ant-select-selector')[0]);
    fireEvent.click(await screen.findByTitle('按机器')); // i18n-keep: select option from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
    await waitFor(() => expect(screen.getByText('维度分布（按机器）')).toBeTruthy()); // i18n-keep: card title from src/components/RemoteDesktop/RemoteSessionReportModal.tsx
  });

  it('table shows no undefined for unknown backend protocols (falls back to raw value)', async () => {
    mockedList.mockResolvedValue(
      makeReport({
        data: [
          {
            id: 9,
            sessionId: 'odd',
            agentId: 'agent-z',
            operator: 'erin',
            // Value outside the backend protocol allowlist (possible during rollout/rollback)
            protocol: 'spice' as RemoteSessionEntry['protocol'],
            host: '10.0.0.9',
            port: 5900,
            readOnly: true,
            record: false,
            status: 'closed',
            startedAt: '2026-09-25T10:00:00Z',
            durationMs: 1000,
          },
        ],
        total: 1,
      }),
    );
    renderModal();
    await waitFor(() => expect(screen.getByText('erin')).toBeTruthy());
    expect(screen.getByText('spice')).toBeTruthy();
  });
});
