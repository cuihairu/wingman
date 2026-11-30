import { fetchJSON } from '@/services/core/http';

// ========== User Management ==========

export interface AdminUser {
  id: number;
  username: string;
  role: string;
  active: boolean;
  createdAt?: string;
  updatedAt?: string;
}

export interface ListUsersParams {
  page?: number;
  size?: number;
  role?: string;
  keyword?: string;
}

export interface ListUsersResponse {
  items: AdminUser[];
  total: number;
}

export interface CreateUserPayload {
  username: string;
  password: string;
  role?: string;
  active?: boolean;
}

export interface UpdateUserPayload {
  role?: string;
  active?: boolean;
}

export async function listUsers(params: ListUsersParams = {}): Promise<ListUsersResponse> {
  const search = new URLSearchParams();
  if (params.page) search.set('page', String(params.page));
  if (params.size) search.set('size', String(params.size));
  if (params.role) search.set('role', params.role);
  if (params.keyword) search.set('keyword', params.keyword);
  const suffix = search.toString();
  return fetchJSON<ListUsersResponse>(`/api/admin/users${suffix ? `?${suffix}` : ''}`);
}

export async function createUser(payload: CreateUserPayload): Promise<{ user: AdminUser }> {
  return fetchJSON(`/api/admin/users`, {
    method: 'POST',
    body: JSON.stringify(payload),
  });
}

export async function updateUser(
  id: number,
  payload: UpdateUserPayload,
): Promise<{ user: AdminUser }> {
  return fetchJSON(`/api/admin/users/${id}`, {
    method: 'PUT',
    body: JSON.stringify(payload),
  });
}

export async function deleteUser(id: number): Promise<void> {
  await fetchJSON(`/api/admin/users/${id}`, { method: 'DELETE' });
}

export async function resetUserPassword(id: number, newPassword: string): Promise<void> {
  await fetchJSON(`/api/admin/users/${id}/reset-password`, {
    method: 'POST',
    body: JSON.stringify({ newPassword }),
  });
}

// ========== Role Management ==========

export interface AdminPermission {
  id: number;
  code: string;
  name?: string;
  description?: string;
  category?: string;
  builtin?: boolean;
}

export interface AdminRole {
  id: number;
  code: string;
  name?: string;
  description?: string;
  builtin?: boolean;
  permissions: AdminPermission[];
  createdAt?: string;
}

export interface ListRolesResponse {
  items: AdminRole[];
  total: number;
}

export interface CreateRolePayload {
  code: string;
  name?: string;
  description?: string;
  permissions?: string[];
}

export interface UpdateRolePayload {
  name?: string;
  description?: string;
  permissions?: string[];
}

export async function listRoles(): Promise<ListRolesResponse> {
  return fetchJSON<ListRolesResponse>(`/api/admin/roles`);
}

export async function createRole(payload: CreateRolePayload): Promise<{ role: AdminRole }> {
  return fetchJSON(`/api/admin/roles`, {
    method: 'POST',
    body: JSON.stringify(payload),
  });
}

export async function updateRole(
  code: string,
  payload: UpdateRolePayload,
): Promise<{ role: AdminRole }> {
  return fetchJSON(`/api/admin/roles/${encodeURIComponent(code)}`, {
    method: 'PUT',
    body: JSON.stringify(payload),
  });
}

export async function deleteRole(code: string): Promise<void> {
  await fetchJSON(`/api/admin/roles/${encodeURIComponent(code)}`, { method: 'DELETE' });
}

// ========== Permission Catalog ==========
//
// Note: this function returns the raw backend permission catalog
// (AdminPermission, which only carries the code field), for the Admin/Roles
// pages to use in permission-assignment multi-select. For the resource/action
// split structure required by the Profile page request list, use
// listPermissions from `@/services/api/permissions` instead.
// The two are deliberately named differently to avoid export ambiguity
// when aggregated via `export *`.

export interface ListPermissionCatalogResponse {
  items: AdminPermission[];
  total: number;
}

export async function listPermissionCatalog(
  category?: string,
): Promise<ListPermissionCatalogResponse> {
  const suffix = category ? `?category=${encodeURIComponent(category)}` : '';
  return fetchJSON<ListPermissionCatalogResponse>(`/api/admin/permissions${suffix}`);
}
