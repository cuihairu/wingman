import React, { useEffect, useState } from 'react';
import { useAccess, useIntl } from '@umijs/max';
import { Alert, Button, message, Modal, Popconfirm, Space, Table } from 'antd';
import { DownloadOutlined, DeleteOutlined, PlayCircleOutlined } from '@ant-design/icons';
import RemoteRecordingPlayer from '@/components/RemoteDesktop/RemoteRecordingPlayer';
import {
  deleteRecording,
  downloadRecording,
  fetchRecordingBlob,
  listRecordings,
  type RecordingEntry,
} from '@/services/remote';
import { formatBytes } from '@/services/wingman';
import { extractErrorMessage } from './shared';

// Session recording panel (design §16): searches the guacd recording directory; downloaded .mjs files can be
// converted offline to mp4 with guacenc; deletion requires desktop:control; in-browser playback parses .mjs locally, bypassing the gateway.
// List/error/playback are all internal state to this component; the parent only holds the panel open state.
const RecordingsModal: React.FC<{ open: boolean; onClose: () => void }> = ({ open, onClose }) => {
  const access = useAccess();
  const intl = useIntl();
  const formatMessage = (id: string) => intl.formatMessage({ id });
  const canDesktopControl = Boolean(access.canDesktopControl);

  // In-browser playback (§16 "playback"): pulling the blob and parsing it locally, bypassing the gateway
  const [playingRecording, setPlayingRecording] = useState<string | null>(null);
  const [recordings, setRecordings] = useState<RecordingEntry[]>([]);
  const [recordingsError, setRecordingsError] = useState('');
  const [recordingsLoading, setRecordingsLoading] = useState(false);
  const [deletingRecording, setDeletingRecording] = useState<string | null>(null);

  const fetchRecordings = async (silent = false) => {
    if (!silent) {
      setRecordingsLoading(true);
    }
    setRecordingsError('');
    try {
      setRecordings(await listRecordings());
    } catch (e) {
      // 501 (not configured) and all other errors become panel text: the error message itself carries setup guidance
      setRecordingsError(
        e instanceof Error ? e.message : formatMessage('pages.agents.recordings.listFailed'),
      );
    } finally {
      setRecordingsLoading(false);
    }
  };

  // Fetch the list as soon as the panel opens (the parent button only opens the panel)
  useEffect(() => {
    if (open) {
      fetchRecordings();
    }
  }, [open]);

  const handleDownloadRecording = async (name: string) => {
    try {
      await downloadRecording(name);
    } catch (e) {
      message.error(
        extractErrorMessage(e, formatMessage('pages.agents.recordings.downloadFailed')),
      );
    }
  };
  const handleDeleteRecording = async (name: string) => {
    setDeletingRecording(name);
    try {
      await deleteRecording(name);
      message.success(intl.formatMessage({ id: 'pages.agents.recordings.deleted' }, { name }));
      await fetchRecordings(true);
    } catch (e) {
      message.error(extractErrorMessage(e, formatMessage('pages.agents.recordings.deleteFailed')));
    } finally {
      setDeletingRecording(null);
    }
  };

  return (
    <>
      <Modal
        open={open}
        title={formatMessage('pages.agents.recordings.title')}
        width={680}
        footer={
          <Button type="primary" onClick={onClose}>
            {formatMessage('pages.agents.recordings.close')}
          </Button>
        }
        onCancel={onClose}
      >
        {recordingsError ? (
          <Alert
            type="warning"
            showIcon
            message={formatMessage('pages.agents.recordings.unavailable')}
            description={recordingsError}
            action={
              <Button size="small" onClick={() => fetchRecordings()}>
                {formatMessage('pages.agents.recordings.retry')}
              </Button>
            }
          />
        ) : (
          <Table
            rowKey="name"
            size="small"
            loading={recordingsLoading}
            dataSource={recordings}
            pagination={{ pageSize: 8, hideOnSinglePage: true }}
            locale={{
              emptyText: formatMessage('pages.agents.recordings.empty'),
            }}
            columns={[
              {
                title: formatMessage('pages.agents.recordings.colName'),
                dataIndex: 'name',
                ellipsis: true,
              },
              {
                title: formatMessage('pages.agents.recordings.colSize'),
                dataIndex: 'sizeBytes',
                width: 90,
                render: (v: number) => formatBytes(v),
              },
              {
                title: formatMessage('pages.agents.recordings.colTime'),
                dataIndex: 'modifiedAt',
                width: 170,
                render: (v: string) => (v ? new Date(v).toLocaleString() : '-'),
              },
              {
                title: formatMessage('pages.agents.recordings.colActions'),
                key: 'actions',
                width: 210,
                render: (_: unknown, r: RecordingEntry) => (
                  <Space>
                    <Button
                      type="link"
                      size="small"
                      icon={<PlayCircleOutlined />}
                      onClick={() => setPlayingRecording(r.name)}
                    >
                      {formatMessage('pages.agents.recordings.play')}
                    </Button>
                    <Button
                      type="link"
                      size="small"
                      icon={<DownloadOutlined />}
                      onClick={() => handleDownloadRecording(r.name)}
                    >
                      {formatMessage('pages.agents.recordings.download')}
                    </Button>
                    {canDesktopControl && (
                      <Popconfirm
                        title={intl.formatMessage(
                          { id: 'pages.agents.recordings.deleteConfirm' },
                          { name: r.name },
                        )}
                        description={formatMessage('pages.agents.recordings.deleteIrreversible')}
                        okText={formatMessage('pages.agents.recordings.delete')}
                        okButtonProps={{ danger: true }}
                        onConfirm={() => handleDeleteRecording(r.name)}
                      >
                        <Button
                          type="link"
                          size="small"
                          danger
                          icon={<DeleteOutlined />}
                          loading={deletingRecording === r.name}
                        >
                          {formatMessage('pages.agents.recordings.delete')}
                        </Button>
                      </Popconfirm>
                    )}
                  </Space>
                ),
              },
            ]}
          />
        )}
      </Modal>

      <RemoteRecordingPlayer
        open={playingRecording !== null}
        name={playingRecording ?? ''}
        load={() => fetchRecordingBlob(playingRecording as string)}
        onClose={() => setPlayingRecording(null)}
      />
    </>
  );
};

export default RecordingsModal;
