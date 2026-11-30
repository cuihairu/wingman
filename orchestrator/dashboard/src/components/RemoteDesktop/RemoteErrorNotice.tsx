/**
 * Error and degradation UI (shared module, design §7 item 3, third piece).
 *
 * Remote-session failures fall into three categories with completely
 * different handling, which the UI must distinguish (the most common mistake
 * when a second dashboard copies this is collapsing all three into one
 * generic "connection failed"):
 *
 *  | Category | Typical source | Handling |
 *  |---|---|---|
 *  | Permission denied | 403 desktop:control / RBAC | Guide to request access, **no retry** |
 *  | Capability unconfigured | 501 recording not set, guacd down | Show backend hint |
 *  | Transient disconnect | tunnel dropped | Reopen (one-shot ticket, **no in-place reconnect**) |
 *
 * Single-use tickets are a hard constraint: common-js cannot re-handshake on
 * the existing connection, so "retry" can only mean issuing a fresh ticket
 * and rebuilding the session; whether to do that automatically is up to the
 * consumer.
 */

/** Error classification (determines UI tone and whether retry makes sense) */
export type RemoteErrorKind = 'permission' | 'unconfigured' | 'disconnected' | 'unknown';

export interface ClassifiedRemoteError {
  kind: RemoteErrorKind;
  /** User-facing title */
  title: string;
  /** User-facing detail (preserves the backend's original text, no invented copy) */
  detail: string;
  /** Whether retrying is worthwhile: pointless for permission and configuration problems */
  retryable: boolean;
}

/**
 * classifyRemoteError decides the category from the error string.
 *
 * Classification uses the raw server response (the Go handler's error field
 * is a stable contract, see handlers/guacamole.go / recordings.go), not
 * guessing: a permission code, 501 hint or "permission required" wording
 * decides the case; anything else falls back to unknown with generic copy.
 *
 * detail is always the original text or its fallback: all three matched
 * branches require non-empty text (containing keywords), so there is no
 * "matched branch with empty original" case and no second fallback needed.
 */
export function classifyRemoteError(raw: string): ClassifiedRemoteError {
  const text = (raw || '').trim();
  const lower = text.toLowerCase();

  if (lower.includes('permission') || lower.includes('forbidden') || lower.includes('required')) {
    return {
      kind: 'permission',
      title: '权限不足', // i18n-keep
      detail: text,
      retryable: false,
    };
  }
  if (
    lower.includes('not configured') ||
    lower.includes('not implemented') ||
    lower.includes('501') ||
    lower.includes('unavailable')
  ) {
    return {
      kind: 'unconfigured',
      title: '能力未配置', // i18n-keep
      detail: text,
      retryable: false,
    };
  }
  if (lower.includes('断开') || lower.includes('disconnect') || lower.includes('closed')) { // i18n-keep
    // i18n-keep
    return {
      kind: 'disconnected',
      title: '会话已断开', // i18n-keep
      detail: text,
      retryable: true,
    };
  }
  return {
    kind: 'unknown',
    title: '桌面连接失败', // i18n-keep
    detail: text || '桌面连接失败', // i18n-keep
    retryable: true,
  };
}

export interface RemoteErrorNoticeProps {
  /** Raw backend error / exception message */
  error: string;
  /** Retry callback (no retry button rendered when omitted) */
  onRetry?: () => void;
}

/**
 * RemoteErrorNotice error banner. Permission/configuration cases render no
 * retry (retrying is pointless and only invites repeated clicking); transient
 * and unknown cases render it when onRetry is provided.
 */
export default function RemoteErrorNotice({ error, onRetry }: RemoteErrorNoticeProps) {
  if (!error) {
    return null;
  }
  const info = classifyRemoteError(error);
  return (
    <div
      role="alert"
      data-testid="remote-error-notice"
      style={{
        padding: '8px 12px',
        borderRadius: 4,
        background: info.kind === 'permission' ? '#fff2f0' : '#fffbe6',
        border: `1px solid ${info.kind === 'permission' ? '#ffccc7' : '#ffe58f'}`,
      }}
    >
      <strong>{info.title}</strong>
      <div style={{ fontSize: 12, marginTop: 2 }}>{info.detail}</div>
      {onRetry && info.retryable && <ButtonLike onClick={onRetry}>重试{/* i18n-keep */}</ButtonLike>}
      {/* i18n-keep */}
    </div>
  );
}

// Local button: avoid pulling all of antd Button's style semantics into the
// shared module just for one retry button
function ButtonLike({ children, onClick }: { children: React.ReactNode; onClick: () => void }) {
  return (
    <button
      type="button"
      onClick={onClick}
      style={{
        marginTop: 6,
        padding: '2px 10px',
        fontSize: 12,
        cursor: 'pointer',
        borderRadius: 4,
        border: '1px solid #d9d9d9',
        background: '#fff',
      }}
    >
      {children}
    </button>
  );
}
