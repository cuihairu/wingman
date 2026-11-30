/**
 * Storage API
 * There is no standalone object storage service yet. Avatar uploads are
 * converted to Data URLs and persisted via the Profile API.
 */

export interface UploadOptions {
  path?: string;
  contentType?: string;
}

export interface UploadResult {
  URL?: string;
  key?: string;
  etag?: string;
}

/**
 * Build the avatar object key
 */
export function buildAvatarObjectKey(file: File): string {
  const timestamp = Date.now();
  const ext = file.name.split('.').pop() || 'jpg';
  return `avatars/${timestamp}.${ext}`;
}

/**
 * Upload an asset file
 * Returns a Data URL that can be stored directly as profile.avatar.
 */
export async function uploadAsset(
  file: File,
  options?: UploadOptions,
): Promise<UploadResult | undefined> {
  void options;
  if (typeof URL !== 'undefined' && typeof FileReader !== 'undefined') {
    return new Promise((resolve, reject) => {
      const reader = new FileReader();
      reader.onload = () => {
        resolve({ URL: reader.result as string });
      };
      reader.onerror = reject;
      reader.readAsDataURL(file);
    });
  }
  return undefined;
}
