import {
  AuditOutlined,
  DeleteOutlined,
  DesktopOutlined,
  InfoCircleOutlined,
  NodeIndexOutlined,
  PauseCircleOutlined,
  PlayCircleOutlined,
  ReloadOutlined,
  SafetyCertificateOutlined,
  ScheduleOutlined,
  ThunderboltOutlined,
  VideoCameraOutlined,
  WifiOutlined,
} from '@ant-design/icons';
import {
  PageContainer,
  ProCard,
  type ProColumns,
  ProDescriptions,
  ProTable,
} from '@ant-design/pro-components';
import { useAccess, useIntl, useRequest } from '@umijs/max';
import {
  Button,
  Card,
  Col,
  Input,
  Popover,
  Progress,
  Row,
  Segmented,
  Select,
  Space,
  Statistic,
  Tag,
  Tooltip,
  Typography,
  message,
  Modal,
  Badge,
} from 'antd';
import React, { useState, useEffect } from 'react';
import TriggerFormModal from '@/components/TriggerFormModal';
import VaultManagerModal from '@/components/VaultManagerModal';
import RemoteSessionReportModal from '@/components/RemoteDesktop/RemoteSessionReportModal';
import {
  AgentStatus,
  AgentInfo,
  BatchSummary,
  ScriptInfo,
  batchCreateTrigger,
  batchRunScript,
  batchStopScript,
  getAgents,
  getScripts,
  shutdownAgent,
  setAgentTags,
  formatBytes,
  getAgentStatusColor,
} from '@/services/wingman';
import { countByPlatform, groupAgentsByTag } from '@/utils/agents';
import wsService from '@/services/websocket';
import DesktopConnectModal, { type DesktopConnectForm } from './DesktopConnectModal';
import RecordingsModal from './RecordingsModal';
import BatchResultModal from './BatchResultModal';
import { CapabilityTags, PlatformTag, extractErrorMessage } from './shared';

const { Text } = Typography;

/** Device list view mode: flat <-> grouped by tag */
type ViewMode = 'flat' | 'grouped';

const Agents: React.FC = () => {
  const access = useAccess();
  const intl = useIntl();
  const formatMessage = (id: string) => intl.formatMessage({ id });
  const canAgentManage = Boolean(access.canAgentManage);
  const canScriptRun = Boolean(access.canScriptRun);
  const [selectedAgent, setSelectedAgent] = useState<AgentInfo | null>(null);
  // Remote desktop (Guacamole pixel surface): row actions write initial form values; form state,
  // vault probe state, and connection target are all held inside DesktopConnectModal (DesktopConnectForm)
  const [desktopForm, setDesktopForm] = useState<DesktopConnectForm | null>(null);
  // ===== Credential vault manager modal switch (probing/unlocking inside the connection form lives in DesktopConnectModal) =====
  const [vaultOpen, setVaultOpen] = useState(false);
  // ===== Session recordings (design §16): desktop:view lists/downloads/plays back, desktop:control deletes =====
  const canDesktopView = Boolean(access.canDesktopView);
  const [recordingsOpen, setRecordingsOpen] = useState(false);
  const openRecordings = () => {
    setRecordingsOpen(true);
  };
  // Session audit report (design §11 P1): read-only view, desktop:view is sufficient
  const [sessionReportOpen, setSessionReportOpen] = useState(false);
  const [wsConnected, setWsConnected] = useState(false);
  const [agents, setAgents] = useState<AgentInfo[]>([]); // Local state for real-time updates
  const [tagDraft, setTagDraft] = useState<{ agentId: string; tags: string[] } | null>(null);
  // ===== Batch operations: rowSelection + batch run/stop scripts + batch trigger deployment =====
  const [selectedRowKeys, setSelectedRowKeys] = useState<React.Key[]>([]);
  const [tagFilter, setTagFilter] = useState<string[]>([]); // Filters the view only; does not affect the selection set
  // Batch deployment by tag: selector = checked agentIds ∪ tags matched by tag (the server takes the union).
  // Orthogonal to the "filter by tag" tagFilter — the latter only filters visible rows and does not participate in the deployment selector.
  const [batchTags, setBatchTags] = useState<string[]>([]);
  // List view mode: flat (single table) <-> grouped by tag (one table per group, selection shared across groups)
  const [viewMode, setViewMode] = useState<'flat' | 'grouped'>('flat');
  const [batchModal, setBatchModal] = useState<'run' | 'stop' | null>(null);
  const [scripts, setScripts] = useState<ScriptInfo[]>([]);
  const [scriptsLoading, setScriptsLoading] = useState(false);
  const [runPath, setRunPath] = useState<string | undefined>(undefined);
  const [stopExecutionId, setStopExecutionId] = useState('');
  const [triggerModalOpen, setTriggerModalOpen] = useState(false);
  const [batchResult, setBatchResult] = useState<BatchSummary | null>(null);

  const selectedIds = selectedRowKeys.map(String);
  const requestFailed = formatMessage('pages.agents.requestFailed');
  // Tag options derived (deduplicated) from all agents
  const tagOptions = Array.from(new Set(agents.flatMap((a) => a.tags ?? []))).sort();
  const visibleAgents =
    tagFilter.length === 0
      ? agents
      : agents.filter((a) => (a.tags ?? []).some((t) => tagFilter.includes(t)));
  // Deployment selector (agentIds ∪ tags): buttons disabled when both sides are empty
  const batchSelector = { agentIds: selectedIds, tags: batchTags };
  const batchSelectorEmpty = selectedIds.length === 0 && batchTags.length === 0;
  const batchTagText = batchTags.join(',');
  // Grouped view: group the already tag-filtered visible rows (filtering narrows the scope first)
  const tagGroups = groupAgentsByTag(visibleAgents);
  const platformCounts = countByPlatform(agents);

  // Fetch the agent list. umi's useRequest wrapper injects a default formatResult:
  // r => r?.data (see .umi/plugin-request/request.ts), so the service must return
  // the full ApiResponse envelope, which formatResult unwraps — returning a bare
  // array gets its .data taken a second time, becoming undefined, leaving the list permanently empty.
  const { loading, refresh } = useRequest(async () => getAgents(), {
    onSuccess: (data) => {
      setAgents(Array.isArray(data) ? (data as AgentInfo[]) : []);
    },
    pollingInterval: 10000, // Keep polling infrequent; WebSocket is the primary channel
  });

  // WebSocket connection state
  useEffect(() => {
    const unsubscribe = wsService.onConnectionState((connected) => {
      setWsConnected(connected);
    });

    // Connect to WebSocket
    wsService.connect();

    return () => {
      unsubscribe();
      // Do not disconnect automatically; keep the global connection alive
    };
  }, []);

  // Listen for agent events
  useEffect(() => {
    const unsubscribes: (() => void)[] = [];

    // Agent connected
    unsubscribes.push(
      wsService.onAgentConnected((data) => {
        setAgents((prev) => {
          const exists = prev.some((a) => a.agentId === data.agentId);
          if (exists) {
            // Update the existing agent
            return prev.map((a) =>
              a.agentId === data.agentId ? { ...a, ...data, status: AgentStatus.Online } : a,
            );
          }
          // Add a new agent
          return [...prev, { ...data, status: AgentStatus.Online } as AgentInfo];
        });
        message.success(
          intl.formatMessage(
            { id: 'pages.agents.agentOnline' },
            { name: String(data.hostname || data.agentId) },
          ),
        );
      }),
    );

    // Agent disconnected
    unsubscribes.push(
      wsService.onAgentDisconnected((data) => {
        setAgents((prev) =>
          prev.map((a) => (a.agentId === data.agentId ? { ...a, status: AgentStatus.Offline } : a)),
        );
        message.warning(
          intl.formatMessage(
            { id: 'pages.agents.agentOffline' },
            { name: String(data.hostname || data.agentId) },
          ),
        );
      }),
    );

    // Agent status changed
    unsubscribes.push(
      wsService.onAgentStatusChanged((data) => {
        setAgents((prev) => prev.map((a) => (a.agentId === data.agentId ? { ...a, ...data } : a)));
      }),
    );

    return () => {
      unsubscribes.forEach((unsub) => unsub());
    };
  }, []);

  // Shut down an agent
  const handleShutdown = async (agentId: string) => {
    Modal.confirm({
      title: formatMessage('pages.agents.shutdownConfirmTitle'),
      content: intl.formatMessage({ id: 'pages.agents.shutdownConfirmContent' }, { id: agentId }),
      onOk: async () => {
        try {
          await shutdownAgent(agentId);
          message.success(formatMessage('pages.agents.shutdownSent'));
          refresh();
        } catch (error) {
          message.error(formatMessage('pages.agents.shutdownFailed'));
        }
      },
    });
  };

  // Save tags
  const handleSaveTags = async (agentId: string) => {
    if (!tagDraft) return;
    if (!canAgentManage) {
      message.warning(formatMessage('pages.agents.managePermissionRequired'));
      return;
    }
    try {
      await setAgentTags(agentId, tagDraft.tags);
      message.success(formatMessage('pages.agents.tagsUpdated'));
      setTagDraft(null);
      refresh();
    } catch {
      message.error(formatMessage('pages.agents.tagsUpdateFailed'));
    }
  };

  // ===== Batch operations: always confirm via Modal.confirm first; on completion, show the result table and clear the selection =====

  // showBatchResult renders per-agent results, clears the checkbox selection and tag selector, and refreshes the list
  const showBatchResult = (summary: BatchSummary | undefined) => {
    setBatchResult(summary ?? { total: 0, succeeded: 0, failed: 0, results: [] });
    setSelectedRowKeys([]);
    setBatchTags([]);
    refresh();
  };

  // openBatchRun opens the run-script modal and loads the script list
  const openBatchRun = async () => {
    setRunPath(undefined);
    setBatchModal('run');
    setScriptsLoading(true);
    try {
      const response = await getScripts();
      setScripts(response.data || []);
    } catch (error) {
      message.error(extractErrorMessage(error, requestFailed));
    } finally {
      setScriptsLoading(false);
    }
  };

  const submitBatchRun = () => {
    if (!runPath) {
      message.warning(formatMessage('pages.agents.selectScriptFirst'));
      return;
    }
    Modal.confirm({
      title: formatMessage('pages.agents.batchRunConfirmTitle'),
      content: intl.formatMessage(
        batchTags.length > 0
          ? { id: 'pages.agents.batchRunConfirmContentTags' }
          : { id: 'pages.agents.batchRunConfirmContent' },
        { count: selectedIds.length, target: runPath, tags: batchTagText },
      ),
      okText: formatMessage('pages.agents.batchRun'),
      onOk: async () => {
        try {
          const response = await batchRunScript(batchSelector, runPath);
          if (!response.success) {
            message.error(response.error || formatMessage('pages.agents.batchRunFailed'));
            return;
          }
          setBatchModal(null);
          showBatchResult(response.data);
        } catch (error) {
          message.error(extractErrorMessage(error, requestFailed));
        }
      },
    });
  };

  const submitBatchStop = () => {
    const executionId = stopExecutionId.trim();
    if (!executionId) {
      message.warning(formatMessage('pages.agents.inputExecutionId'));
      return;
    }
    Modal.confirm({
      title: formatMessage('pages.agents.batchStopConfirmTitle'),
      content: intl.formatMessage(
        batchTags.length > 0
          ? { id: 'pages.agents.batchStopConfirmContentTags' }
          : { id: 'pages.agents.batchStopConfirmContent' },
        { count: selectedIds.length, target: executionId, tags: batchTagText },
      ),
      okText: formatMessage('pages.agents.batchStop'),
      onOk: async () => {
        try {
          const response = await batchStopScript(batchSelector, executionId);
          if (!response.success) {
            message.error(response.error || formatMessage('pages.agents.batchStopFailed'));
            return;
          }
          setBatchModal(null);
          showBatchResult(response.data);
        } catch (error) {
          message.error(extractErrorMessage(error, requestFailed));
        }
      },
    });
  };

  // Resource card component
  const ResourceCard: React.FC<{ agent: AgentInfo }> = ({ agent }) => {
    const { cpu, memory, disk, network } = agent.resources;

    return (
      <Card
        size="small"
        title={
          <>
            <ScheduleOutlined /> {formatMessage('pages.agents.systemResources')}
          </>
        }
      >
        <Row gutter={[16, 16]}>
          <Col xs={24} sm={12}>
            <Statistic
              title={formatMessage('pages.agents.cpuUsage')}
              value={cpu.usage}
              suffix="%"
              valueStyle={{
                color: cpu.usage > 80 ? '#ff4d4f' : cpu.usage > 50 ? '#faad14' : '#52c41a',
              }}
            />
            <Progress percent={cpu.usage} size="small" showInfo={false} />
            <Text type="secondary" style={{ fontSize: 12 }}>
              {intl.formatMessage(
                { id: 'pages.agents.coresModel' },
                { cores: cpu.cores, model: cpu.model || 'Unknown' },
              )}
            </Text>
          </Col>
          <Col xs={24} sm={12}>
            <Statistic
              title={formatMessage('pages.agents.memoryUsage')}
              value={memory.usage}
              suffix="%"
              valueStyle={{
                color: memory.usage > 80 ? '#ff4d4f' : memory.usage > 50 ? '#faad14' : '#52c41a',
              }}
            />
            <Progress percent={memory.usage} size="small" showInfo={false} />
            <Text type="secondary" style={{ fontSize: 12 }}>
              {formatBytes(memory.available)} / {formatBytes(memory.total)}
            </Text>
          </Col>
          <Col xs={24} sm={12}>
            <Statistic
              title={formatMessage('pages.agents.diskUsage')}
              value={disk.usage}
              suffix="%"
              valueStyle={{ color: disk.usage > 90 ? '#ff4d4f' : '#52c41a' }}
            />
            <Progress percent={disk.usage} size="small" showInfo={false} />
            <Text type="secondary" style={{ fontSize: 12 }}>
              {formatBytes(disk.available)} / {formatBytes(disk.total)}
            </Text>
          </Col>
          <Col xs={24} sm={12}>
            <Row gutter={8}>
              <Col span={12}>
                <Statistic
                  title={formatMessage('pages.agents.upload')}
                  value={formatBytes(network.up)}
                  suffix="/s"
                  style={{ fontSize: 14 }}
                />
              </Col>
              <Col span={12}>
                <Statistic
                  title={formatMessage('pages.agents.download')}
                  value={formatBytes(network.down)}
                  suffix="/s"
                  style={{ fontSize: 14 }}
                />
              </Col>
            </Row>
            <Text type="secondary" style={{ fontSize: 12 }}>
              {network.localIp}
            </Text>
          </Col>
        </Row>
      </Card>
    );
  };

  const columns: ProColumns<AgentInfo>[] = [
    {
      title: 'Agent ID',
      dataIndex: 'agentId',
      key: 'agentId',
      width: 200,
      render: (_, record) => (
        <Space>
          <NodeIndexOutlined />
          <Text copyable={{ text: record.agentId }}>{record.agentId.slice(0, 12)}...</Text>
        </Space>
      ),
    },
    {
      title: formatMessage('pages.agents.hostname'),
      dataIndex: 'hostname',
      key: 'hostname',
      width: 150,
    },
    {
      title: formatMessage('pages.agents.platform'),
      dataIndex: 'platform',
      key: 'platform',
      width: 120,
      render: (_, record) => <PlatformTag platform={record.platform} />,
    },
    {
      title: formatMessage('pages.agents.capabilities'),
      dataIndex: 'capabilities',
      key: 'capabilities',
      width: 220,
      render: (_, record) => <CapabilityTags record={record} />,
    },
    {
      title: formatMessage('pages.agents.ipAddress'),
      dataIndex: 'ip',
      key: 'ip',
      width: 120,
    },
    {
      title: formatMessage('pages.common.status'),
      dataIndex: 'status',
      key: 'status',
      width: 100,
      render: (_, record) => (
        <Tag color={getAgentStatusColor(record.status)}>{record.status.toUpperCase()}</Tag>
      ),
    },
    {
      title: formatMessage('pages.agents.tags'),
      dataIndex: 'tags',
      key: 'tags',
      width: 180,
      render: (_, record) => {
        const tags = record.tags || [];
        const content = (
          <div style={{ width: 220 }}>
            <Select
              mode="tags"
              style={{ width: '100%' }}
              placeholder={formatMessage('pages.agents.tagInputPlaceholder')}
              value={tagDraft?.agentId === record.agentId ? tagDraft.tags : tags}
              onChange={(vals) => setTagDraft({ agentId: record.agentId, tags: vals as string[] })}
            />
            <div style={{ marginTop: 8, textAlign: 'right' }}>
              <Space>
                <Button size="small" onClick={() => setTagDraft(null)}>
                  {formatMessage('pages.common.cancel')}
                </Button>
                <Button size="small" type="primary" onClick={() => handleSaveTags(record.agentId)}>
                  {formatMessage('pages.common.save')}
                </Button>
              </Space>
            </div>
          </div>
        );
        const tagList = (
          <Space size={[0, 4]} wrap style={{ cursor: canAgentManage ? 'pointer' : 'default' }}>
            {tags.length === 0 ? (
              <Tag style={{ borderStyle: 'dashed' }}>
                {canAgentManage
                  ? formatMessage('pages.agents.addTag')
                  : formatMessage('pages.agents.noTags')}
              </Tag>
            ) : (
              tags.map((t) => (
                <Tag key={t} color="blue">
                  {t}
                </Tag>
              ))
            )}
          </Space>
        );
        if (!canAgentManage) {
          return (
            <Tooltip title={formatMessage('pages.agents.tagPermissionTooltip')}>{tagList}</Tooltip>
          );
        }
        return (
          <Popover
            content={content}
            title={formatMessage('pages.agents.editTags')}
            trigger="click"
            placement="bottom"
          >
            {tagList}
          </Popover>
        );
      },
    },
    {
      title: 'CPU',
      dataIndex: ['resources', 'cpu', 'usage'],
      key: 'cpu',
      width: 100,
      render: (_, record) => (
        <Progress percent={Math.round(record.resources?.cpu?.usage || 0)} size="small" />
      ),
    },
    {
      title: formatMessage('pages.agents.memory'),
      dataIndex: ['resources', 'memory', 'usage'],
      key: 'memory',
      width: 100,
      render: (_, record) => (
        <Progress percent={Math.round(record.resources?.memory?.usage || 0)} size="small" />
      ),
    },
    {
      title: formatMessage('pages.agents.lastActive'),
      dataIndex: 'lastSeen',
      key: 'lastSeen',
      width: 120,
      render: (_, record) => {
        const diff = Date.now() - record.lastSeen;
        if (diff < 60000) return formatMessage('pages.agents.lessThanMinute');
        if (diff < 3600000)
          return intl.formatMessage(
            { id: 'pages.agents.minutesAgo' },
            {
              count: Math.floor(diff / 60000),
            },
          );
        return intl.formatMessage(
          { id: 'pages.agents.hoursAgo' },
          {
            count: Math.floor(diff / 3600000),
          },
        );
      },
    },
    {
      title: formatMessage('pages.common.action'),
      key: 'action',
      width: 120,
      fixed: 'right' as const,
      render: (_: any, record: AgentInfo) => (
        <Space>
          <Tooltip title={formatMessage('pages.agents.viewDetails')}>
            <Button
              type="link"
              size="small"
              icon={<InfoCircleOutlined />}
              onClick={() => setSelectedAgent(record)}
            />
          </Tooltip>
          <Tooltip title="远程桌面" /* i18n-keep: user-visible tooltip label */>
            <Button
              type="link"
              size="small"
              icon={<DesktopOutlined />}
              onClick={() =>
                setDesktopForm({
                  agentId: record.agentId,
                  protocol: record.platform === 'android' ? 'vnc' : 'rdp',
                  port: '',
                  username: '',
                  password: '',
                  readOnly: true,
                  record: false,
                  useSaved: false,
                  saveToVault: false,
                })
              }
              disabled={record.status === AgentStatus.Offline}
            />
          </Tooltip>
          <Tooltip title={formatMessage('pages.agents.shutdownTooltip')}>
            <Button
              type="link"
              size="small"
              danger
              icon={<DeleteOutlined />}
              onClick={() => handleShutdown(record.agentId)}
              disabled={!canAgentManage || record.status === AgentStatus.Offline}
            />
          </Tooltip>
        </Space>
      ),
    },
  ];

  // Device table (flat and grouped views share the same column definitions, selection set, and row-click behavior)
  const renderAgentTable = (dataSource: AgentInfo[]) => (
    <ProTable<AgentInfo>
      columns={columns}
      dataSource={dataSource}
      loading={loading}
      rowKey="agentId"
      search={false}
      options={false}
      rowSelection={
        canScriptRun || canAgentManage
          ? {
              selectedRowKeys,
              onChange: (keys: React.Key[]) => setSelectedRowKeys(keys),
            }
          : undefined
      }
      pagination={
        viewMode === 'grouped'
          ? { pageSize: 5, showSizeChanger: false }
          : { pageSize: 10, showSizeChanger: true }
      }
      onRow={(record) => ({
        onClick: (event) => {
          // Do not open the detail panel when clicking the batch selection checkbox
          if ((event.target as HTMLElement).closest('.ant-table-selection-column')) {
            return;
          }
          setSelectedAgent(record);
        },
        style: { cursor: 'pointer' },
      })}
    />
  );

  return (
    <PageContainer
      header={{
        title: formatMessage('pages.agents.title'),
        subTitle: formatMessage('pages.agents.subtitle'),
        extra: wsConnected ? (
          <Badge status="processing" text={formatMessage('pages.agents.realtimeConnected')} />
        ) : (
          <Space>
            <Badge status="default" text={formatMessage('pages.agents.pollingMode')} />
            <Button size="small" onClick={() => wsService.reconnect()}>
              {formatMessage('pages.agents.reconnect')}
            </Button>
          </Space>
        ),
      }}
    >
      <Row gutter={[16, 16]}>
        {/* Statistic cards */}
        <Col xs={24} sm={6}>
          <Card>
            <Statistic
              title={formatMessage('pages.common.total')}
              value={agents.length}
              prefix={<NodeIndexOutlined />}
            />
            {/* Platform breakdown: desktop/android/ios counts (missing platform counted as desktop) */}
            <div style={{ marginTop: 8 }}>
              {platformCounts.map((entry) => (
                <PlatformTag key={entry.platform} platform={entry.platform} count={entry.count} />
              ))}
            </div>
          </Card>
        </Col>
        <Col xs={24} sm={6}>
          <Card>
            <Statistic
              title={formatMessage('pages.agents.online')}
              value={
                agents.filter(
                  (a: AgentInfo) =>
                    a.status === AgentStatus.Online || a.status === AgentStatus.Idle,
                ).length
              }
              valueStyle={{ color: '#52c41a' }}
            />
          </Card>
        </Col>
        <Col xs={24} sm={6}>
          <Card>
            <Statistic
              title={formatMessage('pages.agents.busy')}
              value={agents.filter((a: AgentInfo) => a.status === AgentStatus.Busy).length}
              valueStyle={{ color: '#faad14' }}
            />
          </Card>
        </Col>
        <Col xs={24} sm={6}>
          <Card>
            <Statistic
              title={formatMessage('pages.agents.offline')}
              value={agents.filter((a: AgentInfo) => a.status === AgentStatus.Offline).length}
              valueStyle={{ color: '#999' }}
            />
          </Card>
        </Col>
      </Row>

      <Row gutter={[16, 16]} style={{ marginTop: 16 }}>
        {/* Agent list */}
        <Col xs={24} lg={selectedAgent ? 16 : 24}>
          <ProCard
            title={formatMessage('pages.agents.list')}
            extra={
              <Space>
                {wsConnected && (
                  <Tag icon={<WifiOutlined />} color="success">
                    {formatMessage('pages.agents.realtimeUpdate')}
                  </Tag>
                )}
                {canDesktopView && (
                  <Button icon={<VideoCameraOutlined />} onClick={openRecordings}>
                    会话录像{/* i18n-keep: user-visible button label */}
                  </Button>
                )}
                {/* Session audit report (design §11 P1): recordings cover files, the report covers behavior */}
                {canDesktopView && (
                  <Button icon={<AuditOutlined />} onClick={() => setSessionReportOpen(true)}>
                    会话审计{/* i18n-keep: user-visible button label */}
                  </Button>
                )}
                {/* Credential vault: master passphrase encrypted storage + connection-time quick reuse (vault.go) */}
                {canDesktopView && (
                  <Button icon={<SafetyCertificateOutlined />} onClick={() => setVaultOpen(true)}>
                    凭据保险箱{/* i18n-keep: user-visible button label */}
                  </Button>
                )}
                <Button icon={<ReloadOutlined />} onClick={refresh} loading={loading}>
                  {formatMessage('pages.common.refresh')}
                </Button>
              </Space>
            }
          >
            {/* Batch toolbar: tag filtering affects the view only; batch buttons are disabled while the selector is empty */}
            <Space style={{ marginBottom: 16, display: 'flex' }} wrap>
              <Select
                mode="multiple"
                allowClear
                placeholder={formatMessage('pages.agents.filterByTag')}
                style={{ minWidth: 200 }}
                value={tagFilter}
                onChange={(vals) => setTagFilter(vals)}
                options={tagOptions.map((tag) => ({ value: tag, label: tag }))}
              />
              {/* View toggle: flat <-> grouped by tag (only meaningful when tags exist) */}
              {tagOptions.length > 0 && (
                <Segmented<ViewMode>
                  value={viewMode}
                  onChange={(val) => setViewMode(val)}
                  options={[
                    { value: 'flat', label: formatMessage('pages.agents.viewFlat') },
                    { value: 'grouped', label: formatMessage('pages.agents.viewGrouped') },
                  ]}
                />
              )}
              {/* Deploy by tag: union with the checkbox selection (see the batch deployment table in docs/architecture-decisions.md) */}
              {canScriptRun && tagOptions.length > 0 && (
                <Select
                  mode="multiple"
                  allowClear
                  placeholder={formatMessage('pages.agents.batchByTags')}
                  style={{ minWidth: 160 }}
                  value={batchTags}
                  onChange={(vals) => setBatchTags(vals)}
                  options={tagOptions.map((tag) => ({ value: tag, label: tag }))}
                />
              )}
              {canScriptRun && (
                <>
                  <Button
                    icon={<PlayCircleOutlined />}
                    disabled={batchSelectorEmpty}
                    onClick={openBatchRun}
                  >
                    {formatMessage('pages.agents.batchRunScript')}
                  </Button>
                  <Button
                    icon={<PauseCircleOutlined />}
                    disabled={batchSelectorEmpty}
                    onClick={() => {
                      setStopExecutionId('');
                      setBatchModal('stop');
                    }}
                  >
                    {formatMessage('pages.agents.batchStopScript')}
                  </Button>
                </>
              )}
              {canAgentManage && (
                <Button
                  icon={<ThunderboltOutlined />}
                  disabled={batchSelectorEmpty}
                  onClick={() => setTriggerModalOpen(true)}
                >
                  {formatMessage('pages.agents.batchDeployTrigger')}
                </Button>
              )}
              {selectedIds.length > 0 && (
                <Text type="secondary">
                  {intl.formatMessage(
                    { id: 'pages.agents.selectedCount' },
                    {
                      count: selectedIds.length,
                    },
                  )}
                </Text>
              )}
              {batchTags.length > 0 && (
                <Text type="secondary">
                  {intl.formatMessage(
                    { id: 'pages.agents.byTagsSelected' },
                    { tags: batchTagText },
                  )}
                </Text>
              )}
            </Space>
            {/* List: a single flat table, or multiple tables grouped by tag (selection shared across groups) */}
            {(viewMode === 'flat' || tagGroups.length === 0) && renderAgentTable(visibleAgents)}
            {viewMode === 'grouped' &&
              tagGroups.map((group) => (
                <ProCard
                  key={group.tag ?? '__ungrouped__'}
                  title={group.tag ?? formatMessage('pages.agents.untaggedGroup')}
                  style={{ marginBottom: 16 }}
                >
                  {renderAgentTable(group.agents)}
                </ProCard>
              ))}
          </ProCard>
        </Col>

        {/* Agent details */}
        {selectedAgent && (
          <Col xs={24} lg={8}>
            <Space direction="vertical" style={{ width: '100%' }} size="large">
              <ProCard
                title={formatMessage('pages.agents.detailTitle')}
                extra={
                  <Button type="text" onClick={() => setSelectedAgent(null)}>
                    {formatMessage('pages.common.close')}
                  </Button>
                }
              >
                <ProDescriptions
                  column={1}
                  dataSource={selectedAgent}
                  columns={[
                    {
                      title: 'Agent ID',
                      dataIndex: 'agentId',
                      render: (_, record) => <Text copyable>{record.agentId}</Text>,
                    },
                    {
                      title: formatMessage('pages.agents.hostname'),
                      dataIndex: 'hostname',
                    },
                    {
                      title: formatMessage('pages.agents.platform'),
                      dataIndex: 'platform',
                      render: (_, record) => <PlatformTag platform={record.platform} />,
                    },
                    {
                      title: formatMessage('pages.agents.capabilities'),
                      dataIndex: 'capabilities',
                      render: (_, record) => <CapabilityTags record={record} />,
                    },
                    {
                      title: formatMessage('pages.agents.ipAddress'),
                      dataIndex: 'ip',
                    },
                    {
                      title: formatMessage('pages.common.status'),
                      dataIndex: 'status',
                      render: (_, record) => (
                        <Tag color={getAgentStatusColor(record.status)}>
                          {record.status.toUpperCase()}
                        </Tag>
                      ),
                    },
                    {
                      title: formatMessage('pages.agents.currentTask'),
                      dataIndex: 'currentTask',
                      render: (task) =>
                        task || <Text type="secondary">{formatMessage('pages.common.none')}</Text>,
                    },
                    {
                      title: formatMessage('pages.agents.os'),
                      dataIndex: ['resources', 'system', 'os'],
                    },
                    {
                      title: formatMessage('pages.agents.arch'),
                      dataIndex: ['resources', 'system', 'arch'],
                    },
                  ]}
                />
              </ProCard>

              <ResourceCard agent={selectedAgent} />
            </Space>
          </Col>
        )}
      </Row>

      {/* Remote desktop (Guacamole pixel surface): one-time ticket + WS tunnel; closing disconnects.
          Connection parameters (protocol/credentials/view-only) are confirmed in a small form before dispatch; the connection is established inside the component. */}
      <DesktopConnectModal form={desktopForm} onCancel={() => setDesktopForm(null)} />

      {/* Credential vault management: master passphrase lifecycle + entry list (relabel/delete) + ciphertext export */}
      <VaultManagerModal open={vaultOpen} onClose={() => setVaultOpen(false)} />

      {/* Session recordings (design §16): searches the guacd recording directory; downloaded .mjs files
          convert offline to mp4 with guacenc; deletion requires desktop:control; list/playback live inside the component */}
      <RecordingsModal open={recordingsOpen} onClose={() => setRecordingsOpen(false)} />

      {/* Remote desktop session audit report (design §11 P1): who took over which machine, when, for how long,
          and how many failures; two sides of the same batch of sessions as the recordings panel (files vs behavior) */}
      {canDesktopView && (
        <RemoteSessionReportModal
          open={sessionReportOpen}
          onCancel={() => setSessionReportOpen(false)}
        />
      )}

      {/* Batch run script: the script list comes from /api/scripts and the server validates paths first */}
      <Modal
        open={batchModal === 'run'}
        title={intl.formatMessage(
          { id: 'pages.agents.batchRunModalTitle' },
          {
            count: selectedIds.length,
          },
        )}
        width={520}
        onOk={submitBatchRun}
        onCancel={() => setBatchModal(null)}
        destroyOnClose
      >
        <Select
          showSearch
          style={{ width: '100%' }}
          placeholder={formatMessage('pages.agents.selectScriptPlaceholder')}
          loading={scriptsLoading}
          value={runPath}
          onChange={(value) => setRunPath(value)}
          optionFilterProp="label"
          options={scripts.map((script) => ({
            value: script.path,
            label: script.path || script.name,
          }))}
        />
      </Modal>

      {/* Batch stop script: executionId is the script name, same semantics as stopping a single agent */}
      <Modal
        open={batchModal === 'stop'}
        title={intl.formatMessage(
          { id: 'pages.agents.batchStopModalTitle' },
          {
            count: selectedIds.length,
          },
        )}
        width={520}
        onOk={submitBatchStop}
        onCancel={() => setBatchModal(null)}
        destroyOnClose
      >
        <Input
          placeholder={formatMessage('pages.agents.executionIdPlaceholder')}
          value={stopExecutionId}
          onChange={(event) => setStopExecutionId(event.target.value)}
        />
      </Modal>

      {/* Batch trigger deployment: reuses the shared form; submitting fans out trigger.add */}
      <TriggerFormModal
        open={triggerModalOpen}
        title={intl.formatMessage(
          batchTags.length > 0
            ? { id: 'pages.agents.batchTriggerModalTitleTags' }
            : { id: 'pages.agents.batchTriggerModalTitle' },
          {
            count: selectedIds.length,
            tags: batchTagText,
          },
        )}
        onSubmit={async (config) => {
          let response;
          try {
            response = await batchCreateTrigger(batchSelector, config);
          } catch (error) {
            throw new Error(extractErrorMessage(error, requestFailed));
          }
          if (!response.success) {
            throw new Error(response.error || formatMessage('pages.agents.batchDeployFailed'));
          }
          setTriggerModalOpen(false);
          showBatchResult(response.data);
        }}
        onClose={() => setTriggerModalOpen(false)}
      />

      {/* Batch operation results: summary + per-agent details (including offline/failure reasons) */}
      <BatchResultModal result={batchResult} onClose={() => setBatchResult(null)} />
    </PageContainer>
  );
};

export default Agents;
