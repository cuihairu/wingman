import { AndroidOutlined, AppleOutlined, DesktopOutlined, MobileOutlined } from '@ant-design/icons';
import { Space, Tag, Typography } from 'antd';
import type { AgentInfo } from '@/services/wingman';

const { Text } = Typography;

// PlatformTag platform identifier: desktop (including the default, for legacy agents that did not report one) -> desktop,
// android -> Android, ios -> Apple, everything else -> mobile device (docs/android-agent-design.md §3.3)
export const PlatformTag: React.FC<{ platform?: string; count?: number }> = ({
  platform,
  count,
}) => {
  const value = platform || 'desktop';
  const icon =
    value === 'android' ? (
      <AndroidOutlined />
    ) : value === 'ios' ? (
      <AppleOutlined />
    ) : value === 'desktop' ? (
      <DesktopOutlined />
    ) : (
      <MobileOutlined />
    );
  const color = value === 'android' ? 'green' : value === 'desktop' ? 'geekblue' : 'default';
  return (
    <Tag icon={icon} color={color}>
      {value.toUpperCase()}
      {count !== undefined ? ` ${count}` : ''}
    </Tag>
  );
};

// CapabilityTags capability vocabulary tags (ADR: Capability System): display each capability
// reported by agent.register; items outside the vocabulary (server-side unknownCapabilities, marked unverified)
// are shown in a warning color and are not filtered on the client.
export const CapabilityTags: React.FC<{ record: AgentInfo }> = ({ record }) => {
  const caps = record.capabilities || [];
  if (caps.length === 0) {
    return <Text type="secondary">—</Text>;
  }
  const unknown = new Set(record.unknownCapabilities || []);
  return (
    <Space size={4} wrap>
      {caps.map((c) => (
        <Tag key={c} color={unknown.has(c) ? 'warning' : 'default'} style={{ fontSize: 11 }}>
          {c}
        </Tag>
      ))}
    </Space>
  );
};

// extractErrorMessage extracts readable text from errors thrown by umi request;
// module-level pure functions cannot access intl, so callers supply the fallback text.
export function extractErrorMessage(error: unknown, fallback: string): string {
  const candidate = error as
    | { data?: { error?: string; message?: string }; message?: string }
    | undefined;
  return candidate?.data?.error || candidate?.data?.message || candidate?.message || fallback;
}
