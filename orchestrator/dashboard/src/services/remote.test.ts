/**
 * Remote desktop service tests: ticket request shape (incl. record) + WS path construction +
 * session recording retrieval (list/download/delete).
 */
import { request } from '@umijs/max';
import {
  createRemoteTicket,
  deleteRecording,
  downloadRecording,
  fetchRecordingBlob,
  guacamoleWSPath,
  listRecordings,
  listRemoteSessions,
  reportRemoteFileOp,
} from './remote';

jest.mock('@umijs/max', () => ({
  request: jest.fn(),
}));

const mockedRequest = request as jest.MockedFunction<typeof request>;

describe('services/remote', () => {
  beforeEach(() => {
    mockedRequest.mockReset();
  });

  describe('createRemoteTicket', () => {
    it('POST /api/remote/tickets returns a ticket', async () => {
      mockedRequest.mockResolvedValueOnce({
        success: true,
        data: { ticket: 'tk-1', expiresAt: '2026-09-23T12:00:00Z' },
      });

      const ticket = await createRemoteTicket({
        agentId: 'agent-1',
        protocol: 'rdp',
        port: 3389,
        username: 'ubuntu',
        password: 'secret',
        readOnly: true,
        width: 1280,
        height: 800,
      });

      expect(ticket.ticket).toBe('tk-1');
      expect(mockedRequest).toHaveBeenCalledWith('/api/remote/tickets', {
        method: 'POST',
        data: {
          agentId: 'agent-1',
          protocol: 'rdp',
          port: 3389,
          username: 'ubuntu',
          password: 'secret',
          readOnly: true,
          width: 1280,
          height: 800,
        },
      });
    });

    it('passes record through in the request body (session recording, design §16)', async () => {
      mockedRequest.mockResolvedValueOnce({
        success: true,
        data: { ticket: 'tk-rec', expiresAt: '2026-09-25T12:00:00Z' },
      });

      await createRemoteTicket({ agentId: 'agent-1', protocol: 'ssh', record: true });

      expect(mockedRequest).toHaveBeenCalledWith('/api/remote/tickets', {
        method: 'POST',
        data: expect.objectContaining({ protocol: 'ssh', record: true }),
      });
    });

    it('throws the backend error when success=false', async () => {
      mockedRequest.mockResolvedValueOnce({
        success: false,
        error: 'desktop:control permission required for control mode',
      });
      await expect(createRemoteTicket({ agentId: 'a', protocol: 'ssh' })).rejects.toThrow(
        'desktop:control permission required for control mode',
      );
    });

    it('throws a fallback error when the response lacks a ticket', async () => {
      mockedRequest.mockResolvedValueOnce({ success: true, data: {} });
      await expect(createRemoteTicket({ agentId: 'a', protocol: 'vnc' })).rejects.toThrow(
        '申请桌面连接票据失败', // i18n-keep: error from src/services/remote.ts
      );
    });
  });

  describe('guacamoleWSPath', () => {
    it('returns the WS tunnel base URL without a query string (ticket goes in connect data, avoiding ?ticket=xx?undefined pollution)', () => {
      expect(guacamoleWSPath()).toBe('ws://localhost:8000/api/remote/guacamole');
    });

    it('upgrades https pages to wss (never downgrade a TLS page to a plaintext tunnel)', () => {
      // jsdom location.protocol is read-only; inject the origin per the signature
      expect(guacamoleWSPath({ protocol: 'https:', host: 'desk.example.com' } as Location)).toBe(
        'wss://desk.example.com/api/remote/guacamole',
      );
    });

    it('keeps ws on http pages (explicit origin, consistent with default location behavior)', () => {
      expect(guacamoleWSPath({ protocol: 'http:', host: 'desk.example.com' } as Location)).toBe(
        'ws://desk.example.com/api/remote/guacamole',
      );
    });
  });

  describe('listRecordings', () => {
    it('GET /api/remote/recordings returns a list', async () => {
      mockedRequest.mockResolvedValueOnce({
        success: true,
        data: [{ name: 'agent-1-sess-9.mjs', sizeBytes: 1024, modifiedAt: '2026-09-25T10:00:00Z' }],
      });

      const list = await listRecordings();

      expect(mockedRequest).toHaveBeenCalledWith('/api/remote/recordings');
      expect(list).toHaveLength(1);
      expect(list[0].name).toBe('agent-1-sess-9.mjs');
    });

    it('success=false (501 unconfigured) throws the backend error for the panel to display guidance', async () => {
      mockedRequest.mockResolvedValueOnce({
        success: false,
        error: 'session recording not configured',
      });
      await expect(listRecordings()).rejects.toThrow('session recording not configured');
    });

    it('throws the fallback message when success=false and no error is present', async () => {
      mockedRequest.mockResolvedValueOnce({ success: false });
      await expect(listRecordings()).rejects.toThrow('获取会话录像列表失败'); // i18n-keep: error from src/services/remote.ts
    });

    it('returns an empty array on success with missing data (panel does not crash)', async () => {
      mockedRequest.mockResolvedValueOnce({ success: true });
      await expect(listRecordings()).resolves.toEqual([]);
    });
  });

  describe('downloadRecording', () => {
    beforeEach(() => {
      // jsdom does not implement createObjectURL: stub it for the download path
      (URL as unknown as { createObjectURL: jest.Mock }).createObjectURL = jest.fn(
        () => 'blob:mock',
      );
      (URL as unknown as { revokeObjectURL: jest.Mock }).revokeObjectURL = jest.fn();
    });

    it('a blob response triggers a browser download (name encoded into the path)', async () => {
      mockedRequest.mockResolvedValueOnce(new Blob(['session-bytes']));

      await downloadRecording('agent-1-sess-9.mjs');

      expect(mockedRequest).toHaveBeenCalledWith(
        '/api/remote/recordings/agent-1-sess-9.mjs/download',
        {
          responseType: 'blob',
        },
      );
      expect(URL.createObjectURL).toHaveBeenCalled();
      expect(URL.revokeObjectURL).toHaveBeenCalledWith('blob:mock');
    });

    it('a non-blob response (e.g. already parsed to a string) still triggers a download', async () => {
      mockedRequest.mockResolvedValueOnce('raw-session-bytes');

      await downloadRecording('agent-1-sess-9.mjs');

      expect(URL.createObjectURL).toHaveBeenCalled();
      const blob = (URL.createObjectURL as jest.Mock).mock.calls[0][0] as Blob;
      expect(blob).toBeInstanceOf(Blob);
    });
  });

  describe('fetchRecordingBlob', () => {
    beforeEach(() => {
      // setupTests may have provided createObjectURL already; reset counts after download tests
      (URL as unknown as { createObjectURL: jest.Mock }).createObjectURL = jest.fn();
    });

    it('fetches a recording Blob (path encoded, blob passed through, no download)', async () => {
      const blob = new Blob(['session-bytes']);
      mockedRequest.mockResolvedValueOnce(blob);

      await expect(fetchRecordingBlob('a b/session.mjs')).resolves.toBe(blob);

      expect(mockedRequest).toHaveBeenCalledWith(
        `/api/remote/recordings/${encodeURIComponent('a b/session.mjs')}/download`,
        { responseType: 'blob' },
      );
      expect(URL.createObjectURL).not.toHaveBeenCalled();
    });

    it('wraps a non-blob response (e.g. already parsed to a string) in a Blob', async () => {
      mockedRequest.mockResolvedValueOnce('raw-session-bytes');

      const blob = await fetchRecordingBlob('a.mjs');

      expect(blob).toBeInstanceOf(Blob);
      await expect(blob.text()).resolves.toBe('raw-session-bytes');
    });
  });

  describe('deleteRecording', () => {
    it('DELETE /api/remote/recordings/:name', async () => {
      mockedRequest.mockResolvedValueOnce({ success: true, data: null });

      await deleteRecording('gone.mjs');

      expect(mockedRequest).toHaveBeenCalledWith('/api/remote/recordings/gone.mjs', {
        method: 'DELETE',
      });
    });

    it('throws the backend error when success=false', async () => {
      mockedRequest.mockResolvedValueOnce({
        success: false,
        error: 'desktop:control permission required',
      });
      await expect(deleteRecording('gone.mjs')).rejects.toThrow(
        'desktop:control permission required',
      );
    });

    it('throws the fallback message when success=false and no error is present', async () => {
      mockedRequest.mockResolvedValueOnce({ success: false });
      await expect(deleteRecording('gone.mjs')).rejects.toThrow('删除会话录像失败'); // i18n-keep: error from src/services/remote.ts
    });
  });

  describe('listRemoteSessions', () => {
    const emptyReport = {
      data: [],
      total: 0,
      page: 1,
      size: 20,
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
    };

    it('builds no query string without parameters', async () => {
      mockedRequest.mockResolvedValueOnce({ success: true, data: emptyReport });

      await listRemoteSessions();

      expect(mockedRequest).toHaveBeenCalledWith('/api/remote/sessions');
    });

    it('assembles every filter parameter (URLSearchParams encoding)', async () => {
      mockedRequest.mockResolvedValueOnce({ success: true, data: emptyReport });

      await listRemoteSessions({
        page: 2,
        size: 10,
        agentId: 'agent a/1',
        protocol: 'rdp',
        operator: 'alice',
        status: 'closed',
        mode: 'control',
        record: true,
        start: '2026-09-01T00:00:00Z',
        end: '2026-09-25T00:00:00Z',
        groupBy: 'operator',
        bucket: 'month',
      });

      const url = mockedRequest.mock.calls[0][0] as string;
      expect(url.startsWith('/api/remote/sessions?')).toBe(true);
      const qs = new URLSearchParams(url.split('?')[1]);
      expect(qs.get('page')).toBe('2');
      expect(qs.get('size')).toBe('10');
      expect(qs.get('agentId')).toBe('agent a/1');
      expect(qs.get('protocol')).toBe('rdp');
      expect(qs.get('operator')).toBe('alice');
      expect(qs.get('status')).toBe('closed');
      expect(qs.get('mode')).toBe('control');
      expect(qs.get('record')).toBe('true');
      expect(qs.get('start')).toBe('2026-09-01T00:00:00Z');
      expect(qs.get('end')).toBe('2026-09-25T00:00:00Z');
      expect(qs.get('groupBy')).toBe('operator');
      expect(qs.get('bucket')).toBe('month');
    });

    it('omits empty/undefined/null values from the query (avoid ?k= noise)', async () => {
      mockedRequest.mockResolvedValueOnce({ success: true, data: emptyReport });

      await listRemoteSessions({
        page: undefined,
        agentId: '',
        operator: null as unknown as undefined,
        record: false,
        mode: undefined,
      });

      expect(mockedRequest).toHaveBeenCalledWith('/api/remote/sessions?record=false');
    });

    it('passes through all four backend view blocks verbatim', async () => {
      mockedRequest.mockResolvedValueOnce({
        success: true,
        data: {
          data: [{ id: 1, sessionId: 's1' }],
          total: 1,
          page: 1,
          size: 10,
          summary: {
            total: 1,
            closed: 1,
            failed: 0,
            recorded: 0,
            control: 1,
            viewOnly: 0,
            totalMsSum: 5,
          },
          groups: [{ key: 'rdp', count: 1, msSum: 5, failed: 0 }],
          buckets: [{ bucket: '2026-09-25T00:00:00Z', count: 1, failed: 0, msSum: 5 }],
        },
      });

      const report = await listRemoteSessions();

      expect(report.total).toBe(1);
      expect(report.data).toHaveLength(1);
      expect(report.summary.totalMsSum).toBe(5);
      expect(report.groups[0].key).toBe('rdp');
      expect(report.buckets[0].count).toBe(1);
    });

    it('falls back field by field when the response omits fields (frontend must not crash)', async () => {
      mockedRequest.mockResolvedValueOnce({ success: true, data: undefined });
      const empty = await listRemoteSessions();
      expect(empty).toEqual({
        data: [],
        total: 0,
        page: 1,
        size: 20,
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

      mockedRequest.mockResolvedValueOnce({
        success: true,
        data: { groups: undefined, buckets: undefined },
      });
      const partial = await listRemoteSessions();
      expect(partial.groups).toEqual([]);
      expect(partial.buckets).toEqual([]);
      expect(partial.page).toBe(1);
    });

    it('throws the backend error when success=false', async () => {
      mockedRequest.mockResolvedValueOnce({
        success: false,
        error: 'desktop:view permission required',
      });
      await expect(listRemoteSessions()).rejects.toThrow('desktop:view permission required');
    });

    it('throws the fallback message when success=false and no error is present', async () => {
      mockedRequest.mockResolvedValueOnce({ success: false });
      await expect(listRemoteSessions()).rejects.toThrow('获取会话审计报表失败'); // i18n-keep: error from src/services/remote.ts
    });
  });

  describe('reportRemoteFileOp', () => {
    it('POST /api/remote/file-ops sends the payload verbatim in the request body', async () => {
      mockedRequest.mockResolvedValueOnce({ success: true, data: null });

      await reportRemoteFileOp({
        ticket: 'tk-1',
        action: 'download',
        path: '/var/log/app.log',
        result: 'ok',
        sizeBytes: 1234,
        attempts: 2,
      });

      expect(mockedRequest).toHaveBeenCalledWith('/api/remote/file-ops', {
        method: 'POST',
        data: {
          ticket: 'tk-1',
          action: 'download',
          path: '/var/log/app.log',
          result: 'ok',
          sizeBytes: 1234,
          attempts: 2,
        },
      });
    });

    it('propagates failures verbatim (callers swallow errors fire-and-forget; audit never blocks the main flow)', async () => {
      mockedRequest.mockRejectedValueOnce(new Error('network down'));
      await expect(
        reportRemoteFileOp({ action: 'upload', path: '/a', result: 'fail' }),
      ).rejects.toThrow('network down');
    });
  });
});
