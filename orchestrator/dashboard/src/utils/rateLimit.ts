/**
 * Text for the 429 response from login rate limiting (server RateLimitMiddleware:
 * 5 failures / 15 minutes -> 30-minute ban): renders a "try again in N minutes"
 * message from the server's retry_after_seconds field, falling back to a generic
 * message without a duration when the field is missing. Shared by
 * requestErrorConfig (global error handling) and the login page (local catch
 * fallback) to keep the two messages consistent.
 */
export function formatRateLimitMessage(retryAfterSeconds?: unknown): string {
  const sec = Number(retryAfterSeconds);
  if (Number.isFinite(sec) && sec > 0) {
    const minutes = Math.max(1, Math.ceil(sec / 60));
    return `尝试过于频繁，请 ${minutes} 分钟后再试`; // i18n-keep: user-visible toast
  }
  return '尝试过于频繁，请稍后再试'; // i18n-keep: user-visible toast
}
