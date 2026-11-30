import React, { useEffect, useState } from 'react';
import { useIntl } from '@umijs/max';
import { Button, Checkbox, Input, message, Modal, Select, Space, Typography } from 'antd';
import type { RemoteProtocol } from '@/services/remote';
import {
  getVaultStatus,
  listVaultCredentials,
  saveVaultCredential,
  unlockVault,
  type VaultEntryMeta,
  type VaultStatus,
} from '@/services/vault';
import RemoteDesktopModal from '@/components/RemoteDesktopModal';

const { Text } = Typography;

/** Initial values for the remote desktop connection form: row actions prefilled by agent platform (android -> vnc, others -> rdp) */
export interface DesktopConnectForm {
  agentId: string;
  protocol: RemoteProtocol;
  port: string;
  username: string;
  password: string;
  readOnly: boolean;
  record: boolean;
  /** Fill missing fields with stored credentials from the vault (injected by the server; explicit input takes priority) */
  useSaved: boolean;
  /** Save the entered credentials to the vault when connecting */
  saveToVault: boolean;
}

// Remote desktop (Guacamole pixel surface) connection flow: a connection parameter form plus credential
// vault probing/inline unlock, then connect on confirmation (RemoteDesktopModal uses a one-time ticket + WS tunnel; closing disconnects).
// Form state and vault probe state are internal to this component; the parent only holds the initial values for the open action.
const DesktopConnectModal: React.FC<{
  form: DesktopConnectForm | null;
  onCancel: () => void;
}> = ({ form, onCancel }) => {
  const intl = useIntl();
  const formatMessage = (id: string) => intl.formatMessage({ id });

  // Form draft: synced when a parent row action resets the initial form values; edits only affect the draft
  const [draft, setDraft] = useState<DesktopConnectForm | null>(form);
  useEffect(() => {
    setDraft(form);
  }, [form]);

  // ===== Credential vault (probe state for the connection form) =====
  const [vaultStatus, setVaultStatus] = useState<VaultStatus | null>(null);
  const [vaultEntries, setVaultEntries] = useState<VaultEntryMeta[]>([]);
  const [unlockInput, setUnlockInput] = useState('');
  const [unlockBusy, setUnlockBusy] = useState(false);

  // Probe the vault when the connection form opens or its target changes: if stored credentials exist for
  // this target and the vault is unlocked, enable reuse by default (username/password can be left blank).
  // Probe failures are silent (manual entry is the fallback when the vault is unavailable; connection is not blocked).
  const desktopFormOpen = draft !== null;
  useEffect(() => {
    if (!desktopFormOpen || !draft) {
      return undefined;
    }
    let cancelled = false;
    Promise.all([getVaultStatus(), listVaultCredentials()])
      .then(([status, entries]) => {
        if (cancelled) {
          return;
        }
        setVaultStatus(status);
        setVaultEntries(entries);
        setDraft((prev) => {
          if (!prev) {
            return prev;
          }
          const hit = entries.some(
            (entry) => entry.agentId === prev.agentId && entry.protocol === prev.protocol,
          );
          return { ...prev, useSaved: hit && status.unlocked };
        });
      })
      .catch(() => undefined);
    return () => {
      cancelled = true;
    };
    // Probe only when the modal opens/closes or the target changes; typing in inputs does not re-probe
  }, [desktopFormOpen, draft?.agentId, draft?.protocol]);

  // Inline unlock for the connection form: on success, refresh the probe and enable credential reuse by default
  const inlineUnlock = async () => {
    if (!unlockInput) {
      return;
    }
    setUnlockBusy(true);
    try {
      await unlockVault(unlockInput);
      const [status, entries] = await Promise.all([getVaultStatus(), listVaultCredentials()]);
      setVaultStatus(status);
      setVaultEntries(entries);
      setUnlockInput('');
      setDraft((prev) => {
        if (!prev) {
          return prev;
        }
        const hit = entries.some(
          (entry) => entry.agentId === prev.agentId && entry.protocol === prev.protocol,
        );
        return { ...prev, useSaved: hit };
      });
      message.success('保险箱已解锁'); // i18n-keep: user-visible success toast
    } catch (err) {
      message.error(err instanceof Error ? err.message : '解锁失败'); // i18n-keep: user-visible error toast
    } finally {
      setUnlockBusy(false);
    }
  };

  // Target pending connection after confirmation (triggers RemoteDesktopModal to establish the connection)
  const [desktopTarget, setDesktopTarget] = useState<{
    agentId: string;
    protocol: RemoteProtocol;
    port: string;
    username: string;
    password: string;
    readOnly: boolean;
    record: boolean;
    useSaved: boolean;
  } | null>(null);

  // Form confirmation: optionally persist credentials to the vault, then freeze the form values as the connection target.
  // A save failure does not block the connection — manually entered credentials still work.
  const openDesktop = async () => {
    if (!draft) {
      return;
    }
    const formValue = { ...draft };
    if (formValue.saveToVault && vaultStatus?.unlocked) {
      try {
        await saveVaultCredential({
          agentId: formValue.agentId,
          protocol: formValue.protocol,
          port: formValue.port ? Number(formValue.port) : undefined,
          label: `${formValue.agentId}·${formValue.protocol.toUpperCase()}`,
          username: formValue.username,
          password: formValue.password || undefined,
        });
        formValue.useSaved = true; // Use the just-saved credentials for this connection
        message.success('凭据已保存到保险箱'); // i18n-keep: user-visible success toast
      } catch (err) {
        message.warning(err instanceof Error ? err.message : '保存到保险箱失败，继续连接'); // i18n-keep: user-visible warning toast
      }
    }
    setDesktopTarget(formValue);
    onCancel();
  };

  return (
    <>
      <Modal
        open={!!draft}
        title={draft ? `远程桌面 - ${draft.agentId}` : ''} // i18n-keep: user-visible modal title
        width={420}
        onOk={openDesktop}
        okText="连接" // i18n-keep: user-visible button label
        onCancel={onCancel}
        destroyOnClose
      >
        <Space direction="vertical" style={{ width: '100%' }} size="middle">
          <Select
            style={{ width: '100%' }}
            value={draft?.protocol}
            onChange={(value) => draft && setDraft({ ...draft, protocol: value })}
            options={[
              { value: 'rdp', label: 'RDP (Windows 桌面)' }, // i18n-keep: user-visible option label
              { value: 'vnc', label: 'VNC (macOS / Linux / Android)' },
              { value: 'ssh', label: 'SSH (终端)' }, // i18n-keep: user-visible option label
            ]}
          />
          <Input
            placeholder={
              draft?.protocol === 'ssh'
                ? '端口（默认 22）' // i18n-keep: user-visible placeholder
                : draft?.protocol === 'vnc'
                  ? '端口（默认 5900）' // i18n-keep: user-visible placeholder
                  : '端口（默认 3389）' // i18n-keep: user-visible placeholder
            }
            value={draft?.port}
            onChange={(e) => draft && setDraft({ ...draft, port: e.target.value })}
          />
          <Input
            placeholder="用户名（可选）" // i18n-keep: user-visible placeholder
            value={draft?.username}
            onChange={(e) => draft && setDraft({ ...draft, username: e.target.value })}
          />
          <Input
            placeholder={draft?.useSaved ? '密码（已存凭据可留空）' : '密码（可选）'} // i18n-keep: user-visible placeholder
            type="password"
            value={draft?.password}
            onChange={(e) => draft && setDraft({ ...draft, password: e.target.value })}
          />
          {/* Credential vault (quick reuse): stored and unlocked -> reuse by default; locked -> inline unlock;
              not configured -> point to the toolbar management modal */}
          {vaultStatus?.configured && !vaultStatus.unlocked && (
            <Space.Compact style={{ width: '100%' }}>
              <Input.Password
                placeholder="保险箱已锁定——输入主口令解锁" // i18n-keep: user-visible placeholder
                value={unlockInput}
                onChange={(e) => setUnlockInput(e.target.value)}
                onPressEnter={inlineUnlock}
              />
              <Button loading={unlockBusy} onClick={inlineUnlock}>
                解锁{/* i18n-keep: user-visible button label */}
              </Button>
            </Space.Compact>
          )}
          {vaultStatus?.unlocked &&
            draft &&
            vaultEntries.some(
              (entry) => entry.agentId === draft.agentId && entry.protocol === draft.protocol,
            ) && (
              <Checkbox
                checked={draft.useSaved}
                onChange={(e) => draft && setDraft({ ...draft, useSaved: e.target.checked })}
              >
                使用保险箱已存凭据（{/* i18n-keep: user-visible checkbox label */}
                {(() => {
                  const hit = vaultEntries.find(
                    (entry) => entry.agentId === draft.agentId && entry.protocol === draft.protocol,
                  );
                  return hit?.label || hit?.username || '已保存'; // i18n-keep: user-visible fallback label
                })()}
                ，用户名/密码留空自动填充）{/* i18n-keep: user-visible checkbox label */}
              </Checkbox>
            )}
          {vaultStatus?.unlocked && (
            <Checkbox
              checked={draft?.saveToVault}
              onChange={(e) => draft && setDraft({ ...draft, saveToVault: e.target.checked })}
            >
              保存到保险箱（下次免输入）{/* i18n-keep: user-visible checkbox label */}
            </Checkbox>
          )}
          {vaultStatus && !vaultStatus.configured && (
            <Text type="secondary">
              保险箱未设置——在工具栏「凭据保险箱」设置主口令后，凭据可加密保存并自动取用{/* i18n-keep: user-visible hint */}
              {/* i18n-keep: user-visible hint text */}
            </Text>
          )}
          <Select
            style={{ width: '100%' }}
            value={draft?.readOnly ? 'view' : 'control'}
            onChange={(value) => draft && setDraft({ ...draft, readOnly: value === 'view' })}
            options={[
              { value: 'view', label: '监看（只读）' }, // i18n-keep: user-visible option label
              { value: 'control', label: '接管（需 desktop:control 权限）' }, // i18n-keep: user-visible option label
            ]}
          />
          <Checkbox
            checked={draft?.record}
            onChange={(e) => draft && setDraft({ ...draft, record: e.target.checked })}
          >
            {formatMessage('pages.agents.recordings.checkboxLabel')}
          </Checkbox>
        </Space>
      </Modal>
      {desktopTarget && (
        <RemoteDesktopModal
          open
          agentId={desktopTarget.agentId}
          protocol={desktopTarget.protocol}
          port={desktopTarget.port ? Number(desktopTarget.port) : undefined}
          username={desktopTarget.username || undefined}
          password={desktopTarget.password || undefined}
          readOnly={desktopTarget.readOnly}
          record={desktopTarget.record}
          useSaved={desktopTarget.useSaved || undefined}
          onCancel={() => setDesktopTarget(null)}
        />
      )}
    </>
  );
};

export default DesktopConnectModal;
