import type { RequestOptions } from '@@/plugin-request/request';
import type { RequestConfig } from '@umijs/max';
import { history } from '@umijs/max';
// Use App.useApp() instances (see app.tsx) to avoid AntD static message warnings
import { getMessage, getNotification } from './utils/antdApp';
import { formatRateLimitMessage } from './utils/rateLimit';

// Mark errors already toasted by the global errorHandler: callers (e.g. the
// login page catch block) can check this to avoid a second toast for the
// same failure.
function markErrorShown(error: unknown) {
  try {
    (error as any).__wmErrorShown = true;
  } catch {
    /* Ignore non-writable objects */
  }
}

// Defer message/notification to avoid calling during render (React 18 concurrent mode)
function defer(fn: () => void) {
  try {
    setTimeout(fn, 0);
  } catch {
    /* no-op */
  }
}
function msgError(text: string) {
  const api = getMessage();
  if (api) defer(() => api.error(text));
}
function msgWarn(text: string) {
  const api = getMessage();
  if (api) defer(() => api.warning(text));
}
function msgInfo(text: string) {
  const api = getMessage();
  if (api) defer(() => api.info(text));
}
function notiOpen(message: string | number | undefined, description?: string) {
  const api = getNotification();
  if (api) defer(() => api.open({ message, description } as any));
}

type RestErrorPayload = {
  error?: string;
  message?: string;
  details?: Record<string, any>;
  // Login rate limiting (429) includes the remaining ban seconds (server RateLimitMiddleware)
  retry_after_seconds?: number;
};

function resolveRestMessage(payload: RestErrorPayload | undefined, status?: number): string {
  const code = String(payload?.error || '')
    .trim()
    .toLowerCase();
  const rawMessage = String(payload?.message || '').trim();
  const zh: Record<string, string> = {
    unauthorized: '未授权', // i18n-keep
    forbidden: '无权限', // i18n-keep
    bad_request: '请求参数无效', // i18n-keep
    validation_failed: '请求参数无效', // i18n-keep
    internal_error: '服务器内部错误', // i18n-keep
    not_found: '资源不存在', // i18n-keep
    unavailable: '服务不可用', // i18n-keep
    conflict: '资源冲突', // i18n-keep
    rate_limited: '请求过于频繁', // i18n-keep
    method_not_allowed: '方法不被允许', // i18n-keep
    not_implemented: '未实现', // i18n-keep
    bad_gateway: '上游服务错误', // i18n-keep
    request_too_large: '请求体过大', // i18n-keep
  };
  const fallbackByStatus: Record<number, string> = {
    400: '请求参数无效', // i18n-keep
    401: '未授权', // i18n-keep
    403: '无权限', // i18n-keep
    404: '资源不存在', // i18n-keep
    409: '资源冲突', // i18n-keep
    422: '请求语义无效', // i18n-keep
    500: '服务器内部错误', // i18n-keep
  };
  // 429 takes precedence over the payload text: use the server's remaining
  // ban seconds to tell the user when to retry.
  if (status === 429) {
    return formatRateLimitMessage(payload?.retry_after_seconds);
  }
  if (rawMessage) return rawMessage;
  if (code && zh[code]) return zh[code];
  if (status && fallbackByStatus[status]) return fallbackByStatus[status];
  return '请求失败'; // i18n-keep
}

/**
 * @name Error handling
 * Built-in error handling from pro; custom changes can be made here
 * @doc https://umijs.org/docs/max/request#配置 // i18n-keep (URL anchor)
 */
export const errorConfig: RequestConfig = {
  // Error handling: the umi@3 error handling scheme.
  errorConfig: {
    // Receive and handle errors
    errorHandler: (error: any, opts: any) => {
      if (opts?.skipErrorHandler) throw error;
      const rawUrl: string | undefined = error?.response?.config?.url || error?.request?.url;
      const url = rawUrl;
      const status: number | undefined = error?.response?.status;
      const payload = error?.response?.data as RestErrorPayload | undefined;
      const errorCode = String(payload?.error || '')
        .trim()
        .toLowerCase();
      const message = resolveRestMessage(payload, status);

      if (status === 403) {
        msgWarn(message);
        if (history.location?.pathname !== '/403') history.push('/403');
        return;
      }
      // Silence expected 401s during boot/login for profile + messages endpoints
      if (status === 401 && url) {
        // A 401 from the login request itself (bad username or password) is
        // reported by the login page catch block; no global "unauthorized"
        // toast on top of it.
        if (url.includes('/auth/login')) {
          return;
        }
        if (url.includes('/api/v1/profile') || url.includes('/api/messages')) {
          // Clear the invalid token and redirect silently (no warning message)
          try {
            localStorage.removeItem('token');
          } catch {}
          history.push('/user/login');
          return;
        }
        // Expired token: redirect to login
        try {
          localStorage.removeItem('token');
        } catch {}
        msgWarn(message);
        history.push('/user/login');
        return;
      }
      if (
        payload &&
        typeof payload === 'object' &&
        (payload.error || payload.message || payload.details)
      ) {
        markErrorShown(error);
        if (errorCode === 'unauthorized') {
          try {
            localStorage.removeItem('token');
          } catch {}
          history.push('/user/login');
        } else if (errorCode === 'forbidden') {
          if (history.location?.pathname !== '/403') history.push('/403');
        }
        msgError(message);
        return;
      }
      // Compatibility with a few legacy success/errorCode/errorMessage shapes; can be removed later
      const legacyInfo = error?.info;
      if (error.name === 'BizError' && legacyInfo) {
        const legacyMessage = String(legacyInfo.errorMessage || '请求失败'); // i18n-keep
        if (legacyInfo.showType === 3) {
          notiOpen(String(legacyInfo.errorCode || ''), legacyMessage);
          return;
        }
        msgError(legacyMessage);
        return;
      }
      if (error.response) {
        // Axios error
        // The request was sent and the server responded with a status code,
        // but the status code was outside the 2xx range
        msgError(resolveRestMessage(undefined, error.response.status));
      } else if (error.request) {
        // The request was sent but no response was received
        // `error.request` is an XMLHttpRequest instance in the browser,
        // and an http.ClientRequest instance in node.js
        msgError('无响应，请稍后重试'); // i18n-keep
      } else {
        // Something went wrong while sending the request
        msgError('请求异常，请稍后重试'); // i18n-keep
      }
    },
  },

  // Request interceptors
  requestInterceptors: [
    (config: RequestOptions) => {
      const headers = {
        ...(config.headers || {}),
      } as Record<string, any>;
      const isASCII = (s?: string | null) => !!s && /^[\x00-\x7F]*$/.test(s);
      const token = localStorage.getItem('token');
      if (token) headers['Authorization'] = `Bearer ${token}`;
      const gid = localStorage.getItem('game_id');
      const env = localStorage.getItem('env');
      // HTTP header values must be ASCII per XHR spec; skip if contains non-ASCII to avoid runtime error
      if (isASCII(gid)) headers['X-Game-ID'] = gid as string;
      if (isASCII(env)) headers['X-Env'] = env as string;
      // URLs are left untouched: each service explicitly declares prefixes
      // matching the server routes (/api/* uses the wingman compatibility
      // group, /api/v1/* the versioned group; see server/main.go).
      return { ...config, headers };
    },
  ],
};
