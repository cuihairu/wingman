/** Shared types within the Profile page (permission application target item; catalog entry and fallback template share the same shape) */
export type PermissionApplyItem = {
  id: string;
  name: string;
  description?: string;
  resource: string;
  action: string;
  category?: string;
};
