/**
 * Base64 encode/decode for Guacamole stream payloads (shared module).
 *
 * Guacamole blob/clipboard payloads are base64 text, but `btoa`/`atob` only
 * accept latin1 — Chinese/emoji throws InvalidCharacterError. Going through
 * UTF-8 bytes is the only dependency-free correct approach on the browser
 * side (same idea as guacamole-common-js's internal Guacamole.StringUtils).
 */

/** text → base64 (via UTF-8 bytes, bypassing btoa's latin1 limitation) */
export function guacEncodeBase64(text: string): string {
  const bytes = new TextEncoder().encode(text);
  let binary = '';
  bytes.forEach((b) => {
    binary += String.fromCharCode(b);
  });
  return btoa(binary);
}

/** base64 → text (via UTF-8 bytes) */
export function guacDecodeBase64(data: string): string {
  const binary = atob(data);
  const bytes = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i += 1) {
    bytes[i] = binary.charCodeAt(i);
  }
  return new TextDecoder().decode(bytes);
}

/** base64 → Uint8Array (for file download aggregation: binary skips the text hop) */
export function guacDecodeBase64ToBytes(data: string): Uint8Array<ArrayBuffer> {
  const binary = atob(data);
  // Explicit `new ArrayBuffer` then wrap in Uint8Array: TS 5.7+ TypedArray
  // generics infer Uint8Array<ArrayBuffer> from it (required by BlobPart);
  // a plain `new Uint8Array(len)` would land on ArrayBufferLike (which
  // includes SharedArrayBuffer), and the Blob constructor rejects it.
  const bytes = new Uint8Array(new ArrayBuffer(binary.length));
  for (let i = 0; i < binary.length; i += 1) {
    bytes[i] = binary.charCodeAt(i);
  }
  return bytes;
}
