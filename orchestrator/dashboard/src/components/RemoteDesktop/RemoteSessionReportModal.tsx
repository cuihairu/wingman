/**
 * Remote desktop session audit panel (design §11 P1 "Audit report presentation").
 *
 * Mounted next to the recording management panel at the Agents page's "session
 * recordings" entry — two facets of the same sessions: the recording panel
 * handles **files** (download/delete), this panel handles **behavior** (who
 * viewed/took over which machine, for how long, with how many failures).
 *
 * All metrics come from one server response (list + summary + dimension
 * aggregation + time trend); the frontend does no re-aggregation — the backend
 * guarantees a consistent basis across all four views, and recomputing in the
 * frontend would only introduce divergence.
 */
import { useCallback, useEffect, useState } from 'react';
import {
  Alert,
  Button,
  Card,
  Col,
  Modal,
  Row,
  Select,
  Space,
  Statistic,
  Table,
  Tag,
  Typography,
} from 'antd';
import { ReloadOutlined } from '@ant-design/icons';
import {
  listRemoteSessions,
  type RemoteSessionBucket,
  type RemoteSessionEntry,
  type RemoteSessionGroup,
  type RemoteSessionQuery,
  type RemoteSessionSummary,
} from '@/services/remote';

const { Text } = Typography;

const STATUS_LABEL: Record<RemoteSessionEntry['status'], string> = {
  closed: '正常断开', // i18n-keep
  failed: '建连失败', // i18n-keep
};

const PROTOCOL_LABEL: Record<RemoteSessionEntry['protocol'], string> = {
  rdp: 'RDP',
  vnc: 'VNC',
  ssh: 'SSH',
};

const GROUP_BY_LABEL: Record<NonNullable<RemoteSessionQuery['groupBy']>, string> = {
  protocol: '按协议', // i18n-keep
  operator: '按操作者', // i18n-keep
  agentId: '按机器', // i18n-keep
};

const BUCKET_LABEL: Record<NonNullable<RemoteSessionQuery['bucket']>, string> = {
  hour: '按小时', // i18n-keep
  day: '按天', // i18n-keep
  week: '按周', // i18n-keep
  month: '按月', // i18n-keep
};

/** Session duration formatter (ms → human readable; 0 renders as 0ms to
 *  distinguish "instant" from "no duration") */
function formatDuration(ms: number): string {
  if (ms <= 0) {
    return '0ms';
  }
  const s = Math.floor(ms / 1000);
  if (s < 60) {
    return `${s}秒`; // i18n-keep
  }
  const m = Math.floor(s / 60);
  if (m < 60) {
    return `${m}分${s % 60}秒`; // i18n-keep
  }
  const h = Math.floor(m / 60);
  return `${h}时${m % 60}分`; // i18n-keep
}

/**
 * Display names for dimension keys.
 *
 * With groupBy=protocol the key is the protocol name (rdp/vnc/ssh) → show the
 * friendly name; keys of the other dimensions (operator/agentId) are
 * usernames/machine names and are shown as-is.
 * Unknown protocols (gray-release values outside the backend whitelist) fall
 * back to the raw value instead of rendering "undefined".
 */
function formatGroupKey(key: string, groupBy: NonNullable<RemoteSessionQuery['groupBy']>): string {
  if (groupBy !== 'protocol') {
    return key;
  }
  return PROTOCOL_LABEL[key as RemoteSessionEntry['protocol']] ?? key;
}

export interface RemoteSessionReportModalProps {
  open: boolean;
  onCancel: () => void;
  /** Preset time window (hours); omit for no preset */
  defaultWindowHours?: number;
}

const EMPTY_SUMMARY: RemoteSessionSummary = {
  total: 0,
  closed: 0,
  failed: 0,
  recorded: 0,
  control: 0,
  viewOnly: 0,
  totalMsSum: 0,
};

/** RemoteSessionReportModal session audit report modal (controlled toggle, owns query state). */
export default function RemoteSessionReportModal({
  open,
  onCancel,
  defaultWindowHours = 168,
}: RemoteSessionReportModalProps) {
  const [entries, setEntries] = useState<RemoteSessionEntry[]>([]);
  const [summary, setSummary] = useState<RemoteSessionSummary>(EMPTY_SUMMARY);
  const [groups, setGroups] = useState<RemoteSessionGroup[]>([]);
  const [buckets, setBuckets] = useState<RemoteSessionBucket[]>([]);
  const [total, setTotal] = useState(0);
  const [page, setPage] = useState(1);
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState('');
  // Filter state (groupBy/bucket shape the report structure; kept separate from
  // the query filters). Narrowed with NonNullable: the initial value is fixed and
  // Select only ever yields the fixed options — declaring them optional would
  // only breed unreachable fallbacks like `|| 'protocol'`.
  const [groupBy, setGroupBy] = useState<NonNullable<RemoteSessionQuery['groupBy']>>('protocol');
  const [bucket, setBucket] = useState<NonNullable<RemoteSessionQuery['bucket']>>('day');
  const [mode, setMode] = useState<RemoteSessionQuery['mode'] | undefined>(undefined);

  const fetchReport = useCallback(
    async (targetPage: number, silent = false) => {
      if (!silent) {
        setLoading(true);
      }
      setError('');
      try {
        // Default to the last week: remote control is low-frequency, and a
        // full-history default is almost always an empty table
        const since = new Date(Date.now() - defaultWindowHours * 3600 * 1000).toISOString();
        const report = await listRemoteSessions({
          page: targetPage,
          size: 10,
          groupBy,
          bucket,
          mode,
          start: since,
        });
        setEntries(report.data);
        setSummary(report.summary);
        setGroups(report.groups);
        setBuckets(report.buckets);
        setTotal(report.total);
        setPage(report.page);
      } catch (e) {
        setError(e instanceof Error ? e.message : '获取会话审计报表失败'); // i18n-keep
      } finally {
        setLoading(false);
      }
    },
    [defaultWindowHours, groupBy, bucket, mode],
  );

  useEffect(() => {
    if (!open) {
      return;
    }
    // Any dimension/granularity/mode change resets to page 1 and re-queries
    // (otherwise we may sit on an out-of-range empty page)
    fetchReport(1);
  }, [open, fetchReport]);

  const onPageChange = (next: number) => {
    fetchReport(next);
  };

  const onGroupByChange = (next: NonNullable<RemoteSessionQuery['groupBy']>) => setGroupBy(next);
  const onBucketChange = (next: NonNullable<RemoteSessionQuery['bucket']>) => setBucket(next);
  const onModeChange = (next: RemoteSessionQuery['mode'] | 'all') =>
    setMode(next === 'all' ? undefined : next);

  return (
    <Modal
      open={open}
      title="远程桌面会话审计" // i18n-keep
      width={960}
      onCancel={onCancel}
      footer={
        <Space>
          <Select
            size="small"
            value={groupBy}
            style={{ width: 120 }}
            onChange={onGroupByChange}
            options={Object.entries(GROUP_BY_LABEL).map(([value, label]) => ({ value, label }))}
          />
          <Select
            size="small"
            value={bucket}
            style={{ width: 110 }}
            onChange={onBucketChange}
            options={Object.entries(BUCKET_LABEL).map(([value, label]) => ({ value, label }))}
          />
          <Select
            size="small"
            value={mode ?? 'all'}
            style={{ width: 110 }}
            onChange={onModeChange}
            options={[
              { value: 'all', label: '监看+接管' }, // i18n-keep
              { value: 'view', label: '仅监看' }, // i18n-keep
              { value: 'control', label: '仅接管' }, // i18n-keep
            ]}
          />
          {/* Refresh goes silent: no loading flash (the user deliberately clicked
              refresh; layering a spinner on top is just glare) */}
          <Button size="small" icon={<ReloadOutlined />} onClick={() => fetchReport(page, true)}>
            刷新{/* i18n-keep */}
          </Button>
          <Button type="primary" onClick={onCancel}>
            关闭{/* i18n-keep */}
          </Button>
        </Space>
      }
    >
      {error ? (
        <Alert type="warning" showIcon message="会话审计报表不可用" description={error} /> // i18n-keep
      ) : (
        <Space direction="vertical" style={{ width: '100%' }} size="middle">
          {/* Summary: the session composition of the window at a glance */}
          <Row gutter={8}>
            <Col span={4}>
              <Card size="small">
                <Statistic title="会话总数" /* i18n-keep */ value={summary.total} />
                {/* i18n-keep */}
              </Card>
            </Col>
            <Col span={4}>
              <Card size="small">
                <Statistic title="正常断开" /* i18n-keep */ value={summary.closed} />
                {/* i18n-keep */}
              </Card>
            </Col>
            <Col span={4}>
              <Card size="small">
                <Statistic
                  title="建连失败" /* i18n-keep */
                  value={summary.failed}
                  valueStyle={summary.failed > 0 ? { color: '#cf1322' } : undefined}
                />
              </Card>
            </Col>
            <Col span={4}>
              <Card size="small">
                <Statistic title="接管次数" /* i18n-keep */ value={summary.control} />
                {/* i18n-keep */}
              </Card>
            </Col>
            <Col span={4}>
              <Card size="small">
                <Statistic title="监看次数" /* i18n-keep */ value={summary.viewOnly} />
                {/* i18n-keep */}
              </Card>
            </Col>
            <Col span={4}>
              <Card size="small">
                <Statistic title="累计时长" /* i18n-keep */ value={formatDuration(summary.totalMsSum)} />
                {/* i18n-keep */}
              </Card>
            </Col>
          </Row>

          {/* Dimension distribution + time trend (two sections of the same response;
              naturally consistent basis) */}
          <Row gutter={8}>
            <Col span={10}>
              <Card size="small" title={`维度分布（${GROUP_BY_LABEL[groupBy]}）` /* i18n-keep */}>
                {/* i18n-keep */}
                {groups.length === 0 ? (
                  <Text type="secondary">该区间无会话</Text> // i18n-keep
                ) : (
                  <Space direction="vertical" style={{ width: '100%' }} size={4}>
                    {groups.map((g) => (
                      <div key={g.key} style={{ display: 'flex', justifyContent: 'space-between' }}>
                        <Text>{formatGroupKey(g.key, groupBy)}</Text>
                        <Text type="secondary">
                          {g.count} 次 · {formatDuration(g.msSum)}{/* i18n-keep */}
                          {/* i18n-keep */}
                          {g.failed > 0 ? ` · 失败 ${g.failed}` : ''}{/* i18n-keep */}
                          {/* i18n-keep */}
                        </Text>
                      </div>
                    ))}
                  </Space>
                )}
              </Card>
            </Col>
            <Col span={14}>
              <Card size="small" title={`时间趋势（${BUCKET_LABEL[bucket]}）` /* i18n-keep */}>
                {/* i18n-keep */}
                {buckets.length === 0 ? (
                  <Text type="secondary">该区间无会话</Text> // i18n-keep
                ) : (
                  <Space direction="vertical" style={{ width: '100%' }} size={4}>
                    {buckets.map((bk) => (
                      <div
                        key={bk.bucket}
                        style={{ display: 'flex', justifyContent: 'space-between' }}
                      >
                        <Text>{bk.bucket}</Text>
                        <Text type="secondary">
                          {bk.count} 次 · {formatDuration(bk.msSum)}{/* i18n-keep */}
                          {/* i18n-keep */}
                          {bk.failed > 0 ? ` · 失败 ${bk.failed}` : ''}{/* i18n-keep */}
                          {/* i18n-keep */}
                        </Text>
                      </div>
                    ))}
                  </Space>
                )}
              </Card>
            </Col>
          </Row>

          <Table<RemoteSessionEntry>
            rowKey="id"
            size="small"
            loading={loading}
            dataSource={entries}
            pagination={{
              current: page,
              pageSize: 10,
              total,
              onChange: onPageChange,
              hideOnSinglePage: true,
            }}
            locale={{ emptyText: '该区间无会话记录' }} // i18n-keep
            columns={[
              {
                title: '开始时间', // i18n-keep
                dataIndex: 'startedAt',
                width: 165,
                render: (v: string) => new Date(v).toLocaleString(),
              },
              { title: '操作者', dataIndex: 'operator', width: 110 }, // i18n-keep
              { title: '机器', dataIndex: 'agentId', ellipsis: true, width: 130 }, // i18n-keep
              {
                title: '协议', // i18n-keep
                dataIndex: 'protocol',
                width: 70,
                render: (v: RemoteSessionEntry['protocol']) => PROTOCOL_LABEL[v] || v,
              },
              {
                title: '模式', // i18n-keep
                dataIndex: 'readOnly',
                width: 70,
                render: (v: boolean) => (v ? <Tag>监看</Tag> : <Tag color="orange">接管</Tag>), // i18n-keep
              },
              {
                title: '状态', // i18n-keep
                dataIndex: 'status',
                width: 100,
                render: (v: RemoteSessionEntry['status']) =>
                  v === 'failed' ? (
                    <Tag color="red">{STATUS_LABEL[v]}</Tag>
                  ) : (
                    <Tag color="green">{STATUS_LABEL[v]}</Tag>
                  ),
              },
              {
                title: '时长', // i18n-keep
                dataIndex: 'durationMs',
                width: 90,
                render: (v: number) => formatDuration(v),
              },
              {
                title: '录像', // i18n-keep
                dataIndex: 'recordingName',
                width: 70,
                render: (v?: string) =>
                  v ? <Tag color="blue">有</Tag> : <Text type="secondary">-</Text>, // i18n-keep
              },
            ]}
          />
          <Text type="secondary" style={{ fontSize: 12 }}>
            审计仅记录操作者/目标/协议/时长，不含任何凭证与画面内容；进行中的会话不落行，关闭后出现。{/* i18n-keep */}
          </Text>
        </Space>
      )}
    </Modal>
  );
}
