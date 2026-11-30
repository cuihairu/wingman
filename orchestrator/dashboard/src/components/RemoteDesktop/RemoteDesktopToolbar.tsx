/**
 * View-only/takeover status bar + toolbar (shared component, design §7 clause 3 item 4).
 *
 * Reason for extraction: the mode semantics (view-only = no input injection +
 * no send entry points) are a **security constraint** and both UIs must use the
 * same decision, otherwise a second-party integration could easily hide only
 * half of it. The toolbar groups "recording indicator / clipboard / file
 * transfer" in one component so both dashboards only pass props.
 *
 * Constraints (design §14/§15/§16):
 *  - view-only mode: hide clipboard send and upload (the gateway does not
 *    parse commands, so withholding UI entry points is an unambiguous guard);
 *  - VNC has no file channel (none at the RFB protocol layer), so the whole
 *    file UI is not rendered;
 *  - while recording, make it explicit that "keystroke contents are not
 *    recorded" (secure default, design §16).
 */
import { useRef, useState } from 'react';
import { Badge, Button, Input, Space, Tooltip, Typography } from 'antd';
import {
  CopyOutlined,
  DesktopOutlined,
  EyeOutlined,
  FolderOpenOutlined,
  SendOutlined,
  UploadOutlined,
  VideoCameraOutlined,
} from '@ant-design/icons';
import { protocolCapabilities, type RemoteProtocol } from './types';

const { Text } = Typography;

export interface RemoteDesktopToolbarProps {
  protocol: RemoteProtocol;
  /** true = view-only / false = takeover */
  readOnly: boolean;
  /** Whether the session is being recorded (drives the red indicator) */
  record: boolean;
  /** Most recent remote clipboard text (empty string = none) */
  clipboard: string;
  /** Send to the remote clipboard (button not rendered in view-only mode) */
  onSendClipboard: (text: string) => void;
  /** Copy remote clipboard to local (requires a user gesture; caller runs navigator.clipboard) */
  onCopyToLocal: (text: string) => void;
  /** Pick files to upload (disabled in view-only mode; no entry point for VNC) */
  onUploadFiles: (files: FileList | null) => void;
  /** File browser (§15 SSH/SFTP tree): openable only when ready (filesystem
      object reported). Optional — absence means not ready/collapsed; a second
      party may omit the browser entirely. */
  fileBrowserReady?: boolean;
  /** Whether the browser is currently expanded */
  fileBrowserOpen?: boolean;
  /** Expand/collapse the file browser */
  onToggleFileBrowser?: () => void;
}

/** RemoteDesktopToolbar toolbar (no connection logic; purely controlled rendering). */
export default function RemoteDesktopToolbar({
  protocol,
  readOnly,
  record,
  clipboard,
  onSendClipboard,
  onCopyToLocal,
  onUploadFiles,
  fileBrowserReady = false,
  fileBrowserOpen = false,
  onToggleFileBrowser,
}: RemoteDesktopToolbarProps) {
  const [draft, setDraft] = useState('');
  const fileInputRef = useRef<HTMLInputElement>(null);
  const caps = protocolCapabilities(protocol);

  const submitClipboard = () => {
    const text = draft.trim();
    if (!text) {
      return;
    }
    onSendClipboard(text);
    setDraft('');
  };

  const pickFiles = () => {
    fileInputRef.current?.click();
  };

  const onFileChange = (e: React.ChangeEvent<HTMLInputElement>) => {
    onUploadFiles(e.target.files);
    // Reset e.target itself (no ref lookup: the input is always present, so the
    // ref branch would be unreachable), otherwise picking the same file again
    // will not fire change
    e.target.value = '';
  };

  return (
    <Space direction="vertical" style={{ width: '100%' }} size="small">
      {/* Session mode bar: make view-only/takeover semantics explicit
          (view-only = the local machine does not take over remote mouse/keyboard) */}
      <Space size="small">
        <Badge
          color={readOnly ? 'blue' : 'green'}
          text={
            <Text type="secondary" style={{ fontSize: 12 }}>
              {readOnly ? <EyeOutlined /> : <DesktopOutlined />}{' '}
              {readOnly ? '监看模式：键鼠输入不注入远端' : '接管模式：本机键鼠即远端键鼠'}{/* i18n-keep */}
              {/* i18n-keep */}
            </Text>
          }
        />
        {record && (
          <Badge
            color="red"
            status="processing"
            text={
              <Text type="secondary">
                <VideoCameraOutlined /> 会话录制中（按键内容不会被录入录像）{/* i18n-keep */}
              </Text>
            }
          />
        )}
      </Space>

      {/* Clipboard (design §14): receive on all protocols; send only in takeover mode */}
      <Space style={{ width: '100%', justifyContent: 'space-between' }} align="start">
        <Text type="secondary" style={{ whiteSpace: 'nowrap', lineHeight: '32px' }}>
          剪贴板{/* i18n-keep */}
        </Text>
        <div style={{ flex: 1, minWidth: 0 }}>
          {clipboard ? (
            <Space>
              <Text ellipsis style={{ maxWidth: 460, display: 'inline-block' }}>
                {clipboard}
              </Text>
              <Button size="small" icon={<CopyOutlined />} onClick={() => onCopyToLocal(clipboard)}>
                复制到本地{/* i18n-keep */}
              </Button>
            </Space>
          ) : (
            <Text type="secondary" style={{ fontSize: 12 }}>
              远端复制内容将显示在这里{/* i18n-keep */}
            </Text>
          )}
        </div>
      </Space>
      {!readOnly && (
        <Space.Compact style={{ width: '100%' }}>
          <Input
            placeholder="输入文本发送到远端剪贴板" // i18n-keep
            value={draft}
            onChange={(e) => setDraft(e.target.value)}
            onPressEnter={submitClipboard}
            maxLength={65536}
          />
          <Button
            type="primary"
            icon={<SendOutlined />}
            onClick={submitClipboard}
            disabled={!draft.trim()}
          >
            发送{/* i18n-keep */}
          </Button>
        </Space.Compact>
      )}

      {/* File transfer (design §15): SSH uses SFTP, RDP uses drive redirection; VNC has no channel */}
      {caps.fileTransfer && (
        <Space>
          <Button size="small" icon={<UploadOutlined />} disabled={readOnly} onClick={pickFiles}>
            上传文件{readOnly ? '（监看模式不可用）' : ''}{/* i18n-keep */}
            {/* i18n-keep */}
          </Button>
          <Text type="secondary" style={{ fontSize: 12 }}>
            {caps.fileTransferHint}；远端下发的文件自动下载{/* i18n-keep */}
          </Text>
          <input
            ref={fileInputRef}
            type="file"
            multiple
            hidden
            onChange={onFileChange}
            data-testid="remote-file-input"
          />
        </Space>
      )}

      {/* File browser (§15 SSH/SFTP tree): SSH only; usable once the SFTP object is
          reported. View-only mode can still browse/download (read-only actions); the
          upload entry inside the browser is hidden per readOnly — consistent with the
          clipboard precedent of "receive on all protocols, send only in takeover". */}
      {protocol === 'ssh' && (
        <Tooltip
          title={fileBrowserReady ? '浏览远端文件（列目录/下载/上传）' : '等待 SFTP 通道就绪…'} // i18n-keep
        >
          <Button
            size="small"
            icon={<FolderOpenOutlined />}
            disabled={!fileBrowserReady}
            type={fileBrowserOpen ? 'primary' : 'default'}
            onClick={() => onToggleFileBrowser?.()}
            data-testid="remote-fs-toggle"
          >
            文件浏览{/* i18n-keep */}
          </Button>
        </Tooltip>
      )}
    </Space>
  );
}
