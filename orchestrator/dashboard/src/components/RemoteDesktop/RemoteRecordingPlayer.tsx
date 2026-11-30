/**
 * Session recording replay panel (shared component, design §16 "Replay").
 *
 * Controlled Modal: the caller (recording list) supplies name + load (an action
 * that fetches the recording Blob); this component fetches → parses locally with
 * SessionRecording → replays on canvas. Play/pause/seek are all local browser
 * behaviors (blob parsing + canvas drawing), bypassing the gateway with no
 * injection surface; auth and audit for fetching recordings live in the
 * recordings API (desktop:view, desktop.recording_download).
 *
 * Scope note: no variable-speed playback — 1.5.0 SessionRecording has no speed
 * API; re-sequencing frame timing ourselves would duplicate the parser and is
 * not worth it.
 */
import { useCallback, useEffect, useRef, useState } from 'react';
import { Alert, Button, Modal, Slider, Space, Spin, Typography } from 'antd';
import { CaretRightOutlined, PauseOutlined, ReloadOutlined } from '@ant-design/icons';
import { createRecordingPlayer, formatRecordingTime } from './recordingPlayer';
import type { RecordingPlayer } from './recordingPlayer';

const { Text } = Typography;

/** Replay stage height (px); width follows the Modal, picture scales to fit */
const STAGE_HEIGHT = 460;

export interface RemoteRecordingPlayerProps {
  open: boolean;
  /** Recording filename (title and load identifier) */
  name: string;
  /** Action to fetch recording content (injection point for the service-layer
   *  fetchRecordingBlob, for reuse/testing) */
  load: () => Promise<Blob>;
  onClose: () => void;
}

type Phase = 'loading' | 'ready' | 'error';

export default function RemoteRecordingPlayer({
  open,
  name,
  load,
  onClose,
}: RemoteRecordingPlayerProps) {
  const [phase, setPhase] = useState<Phase>('loading');
  const [errorMsg, setErrorMsg] = useState('');
  const [duration, setDuration] = useState(0);
  const [position, setPosition] = useState(0);
  const [playing, setPlaying] = useState(false);
  const [attempt, setAttempt] = useState(0);
  const stageRef = useRef<HTMLDivElement | null>(null);
  const playerRef = useRef<RecordingPlayer | null>(null);
  // load goes through a ref: callers often pass inline arrows; in the
  // dependencies it would rebuild the player on every parent render
  const loadRef = useRef(load);
  loadRef.current = load;

  /** Scale the picture proportionally to the stage (resolution unknown until parsing completes, so skip) */
  const fitScale = useCallback(() => {
    const stage = stageRef.current;
    const player = playerRef.current;
    if (!stage || !player) {
      return;
    }
    const { width, height } = player.displaySize();
    if (width > 0 && stage.clientWidth > 0 && stage.clientHeight > 0) {
      player.scale(Math.min(stage.clientWidth / width, stage.clientHeight / height));
    }
  }, []);

  useEffect(() => {
    if (!open) {
      return undefined;
    }
    let disposed = false;
    setPhase('loading');
    setErrorMsg('');
    setDuration(0);
    setPosition(0);
    setPlaying(false);
    loadRef
      .current()
      .then((blob) => {
        if (disposed) {
          return;
        }
        const player = createRecordingPlayer(blob, {
          onReady: (ms) => {
            setDuration(ms);
            setPhase('ready');
            // Wait a tick for the stage to mount the picture before measuring
            // (onDisplayResize fires fitScale again once the resolution settles)
            requestAnimationFrame(() => fitScale());
          },
          onError: (message) => {
            setPhase('error');
            setErrorMsg(message);
          },
          onPosition: setPosition,
          onPlayingChange: setPlaying,
          onDisplayResize: () => fitScale(),
        });
        playerRef.current = player;
        if (stageRef.current) {
          stageRef.current.appendChild(player.element);
        }
      })
      .catch((e: unknown) => {
        if (disposed) {
          return;
        }
        setPhase('error');
        setErrorMsg(e instanceof Error ? e.message : '录像加载失败'); // i18n-keep
      });
    return () => {
      disposed = true;
      playerRef.current?.dispose();
      playerRef.current = null;
      if (stageRef.current) {
        stageRef.current.innerHTML = '';
      }
    };
  }, [open, name, attempt, fitScale]);

  useEffect(() => {
    if (phase !== 'ready') {
      return undefined;
    }
    const onResize = () => fitScale();
    window.addEventListener('resize', onResize);
    return () => window.removeEventListener('resize', onResize);
  }, [phase, fitScale]);

  const handleSeek = (value: number) => {
    playerRef.current?.seek(value);
    // The seek callback flows back via onseek; set locally first to avoid
    // bouncing back while dragging
    setPosition(value);
  };

  const renderStage = () => {
    if (phase === 'loading') {
      // Spin's tip does not render without children (antd v5 observed), so the
      // text is a separate node
      return (
        <div
          className="remote-recording-loading"
          style={{ padding: '150px 0', textAlign: 'center' }}
        >
          <Spin />
          <Typography.Text type="secondary" style={{ marginLeft: 12 }}>
            正在加载录像…{/* i18n-keep */}
          </Typography.Text>
        </div>
      );
    }
    if (phase === 'error') {
      return (
        <Alert
          type="error"
          showIcon
          message="录像无法回放" // i18n-keep
          description={errorMsg}
          action={
            <Button size="small" icon={<ReloadOutlined />} onClick={() => setAttempt((n) => n + 1)}>
              重试{/* i18n-keep */}
            </Button>
          }
        />
      );
    }
    return null;
  };

  return (
    <Modal
      open={open}
      title={`回放：${name}`} // i18n-keep
      width={960}
      destroyOnClose
      footer={
        <Button type="primary" onClick={onClose}>
          关闭{/* i18n-keep */}
        </Button>
      }
      onCancel={onClose}
    >
      <div
        ref={stageRef}
        data-testid="remote-recording-stage"
        style={{
          height: STAGE_HEIGHT,
          background: '#000',
          borderRadius: 4,
          overflow: 'hidden',
          position: 'relative',
          display: phase === 'ready' ? undefined : 'none',
        }}
      />
      {renderStage()}
      <Space style={{ width: '100%', marginTop: 16 }} align="center">
        <Button
          type="primary"
          shape="circle"
          icon={playing ? <PauseOutlined /> : <CaretRightOutlined />}
          disabled={phase !== 'ready'}
          aria-label={playing ? '暂停' : '播放'} // i18n-keep
          onClick={() => playerRef.current?.toggle()}
        />
        <Slider
          style={{ flex: 1, minWidth: 480, margin: '0 8px' }}
          min={0}
          max={duration || 1}
          step={100}
          value={position}
          disabled={phase !== 'ready'}
          tooltip={{ formatter: (v) => formatRecordingTime(v ?? 0) }}
          onChange={handleSeek}
        />
        <Text type="secondary" style={{ fontVariantNumeric: 'tabular-nums' }}>
          {formatRecordingTime(position)} / {formatRecordingTime(duration)}
        </Text>
      </Space>
    </Modal>
  );
}
